#include "runtime/native_api.hpp"
#include "public/reaweb_native_objects.h"
#include "runtime/external_settings.hpp"
#ifndef _WIN32
#define SWELL_PROVIDED_BY_APP
#include <dlfcn.h>
#include <sys/stat.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#else
#include <sys/uio.h>
#include <unistd.h>
#endif
#endif
#define NOMINMAX
#include <reaper_plugin.h>
#define REAPERAPI_FUNCNAME(x) sdk_##x
#include <reaper_plugin_functions.h>
#include <lice/lice.h>
#include <wingui/virtwnd-skin.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cctype>
#include <charconv>
#include <exception>
#include <tuple>
#include <set>
#include <string_view>
#include <cstring>
#include <ctime>
#include <fstream>
#include <optional>
#include <list>
#include <limits>
#include <type_traits>

namespace reaweb {
bool matching_rex_decoder(PCM_source& original,PCM_source& copy) {
  const auto rate=original.GetSampleRate();
  const auto channels=original.GetNumChannels();
  return original.IsAvailable() && copy.IsAvailable() && channels>0 && channels==copy.GetNumChannels() &&
         std::isfinite(rate) && rate>0 && copy.GetSampleRate()==rate;
}

std::optional<bool> query_video_audio_only(PCM_source& source) {
  if (!source.IsAvailable() || source.GetNumChannels()<1) return std::nullopt;
  const auto rate=source.GetSampleRate();
  if (!std::isfinite(rate) || rate<=0) return std::nullopt;
  int audio_only=0;
  if (source.Extended(PCM_SOURCE_EXT_NOAUDIO,&audio_only,nullptr,nullptr)!=0 ||
      (audio_only!=0 && audio_only!=1)) return std::nullopt;
  return audio_only==1;
}

namespace {
[[noreturn]] void invalid(const std::string& message) { throw Error("INVALID_ARGUMENT", message); }
bool host_786(NativeTask& task) {
  auto version=reinterpret_cast<decltype(sdk_GetAppVersion)>(task.host.native_function("GetAppVersion"));
  if (!version) return false;
  const char* host_version=version();
  if (!host_version) return false;
  std::string_view release(host_version);
  return release.substr(0,release.find('/'))=="7.86";
}
int integer(const Json& v, int low, int high) {
  if (!v.is_number_integer() || v.get<double>() < low || v.get<double>() > high)
    invalid("Integer outside the supported range");
  return v.get<int>();
}

struct MediaSnapshot {
  fs::path directory, file;
  double seconds = 0;
  ~MediaSnapshot() {
    if (!directory.empty()) {
      std::error_code ignored;
      fs::remove_all(directory,ignored);
    }
  }
};

std::vector<unsigned char> read_media_file(const fs::path& source) {
  std::ifstream in(source, std::ios::binary | std::ios::ate);
  auto size = in.tellg();
  if (!in || size < 44 || size > 2*1024*1024) invalid("Expected an app media file of at most 2 MiB");
  std::vector<unsigned char> data(static_cast<size_t>(size));
  in.seekg(0);
  if (!in.read(reinterpret_cast<char*>(data.data()),size)) invalid("Cannot read app media");
  return data;
}
uint32_t little_endian(const unsigned char* data,int bytes) {
  uint32_t value=0;
  for (int i=0;i<bytes;++i) value|=uint32_t(data[i])<<(8*i);
  return value;
}
struct CanonicalWave { int channels,rate,bits; };
CanonicalWave canonical_wave(const unsigned char* data,size_t size) {
  auto tag = [&](size_t off, const char* text) {return !std::memcmp(data+off,text,4);};
  auto le = [&](size_t off,int bytes) {return little_endian(data+off,bytes);};
  if (size<44 || !tag(0,"RIFF") || le(4,4)!=size-8 || !tag(8,"WAVE") || !tag(12,"fmt ") ||
      le(16,4)!=16 || le(20,2)!=1 || !tag(36,"data") || le(40,4)!=size-44)
    invalid("Expected a canonical integer PCM RIFF/WAVE file");
  auto channels=le(22,2), rate=le(24,4), bits=le(34,2), align=le(32,2);
  if (!channels || channels>8 || rate<1000 || rate>192000 || (bits!=16 && bits!=24 && bits!=32) ||
      align!=channels*(bits/8) || le(28,4)!=rate*align || !le(40,4) || le(40,4)%align) invalid("Invalid PCM format");
  return {static_cast<int>(channels),static_cast<int>(rate),static_cast<int>(bits)};
}
struct SampleWave { CanonicalWave format; size_t offset,size; int valid_bits; bool floating; };
SampleWave wave_sample_format(const unsigned char* data,size_t format_size,bool allow_integer_pcm) {
  auto le=[&](size_t offset,int bytes) {return little_endian(data+offset,bytes);};
  if (format_size<16) invalid("Truncated WAV format chunk");
  const auto tag_code=le(0,2);
  bool floating=tag_code==3;
  const int channels=le(2,2), rate=le(4,4), bits=le(14,2), align=le(12,2);
  int valid_bits=bits;
  if (tag_code==0xfffe) {
    const unsigned char audio_subtype_suffix[]={0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
    if (format_size<40 || le(16,2)!=format_size-18 ||
        std::memcmp(data+28,audio_subtype_suffix,sizeof(audio_subtype_suffix)))
      invalid("Invalid extensible WAV format");
    const auto subtype=le(24,4);
    if (subtype!=1 && subtype!=3) invalid("Unsupported extensible WAV subtype");
    floating=subtype==3;
    valid_bits=le(18,2);
    const auto mask=le(20,4);
    int positions=0;
    for (auto remaining=mask;remaining;remaining&=remaining-1) ++positions;
    if (mask && ((mask&~0x3ffffu) || positions!=channels)) invalid("Invalid extensible WAV channel mask");
  } else if ((!floating && !(allow_integer_pcm && tag_code==1)) ||
             (format_size!=16 && format_size!=18) || (format_size==18 && le(16,2)!=0)) {
    invalid("Unknown WAV sample format chunk");
  }
  const bool supported_bits=floating ? (bits==32 || bits==64) && valid_bits==bits :
    (allow_integer_pcm && bits==8) || bits==16 || bits==24 || bits==32;
  if (channels<1 || channels>8 || rate<1000 || rate>192000 || !supported_bits || valid_bits<1 || valid_bits>bits ||
      align!=channels*(bits/8) || le(8,4)!=static_cast<uint32_t>(rate*align))
    invalid("Invalid WAV sample format");
  return {{channels,rate,bits},0,0,valid_bits,floating};
}
SampleWave sample_wave(const std::vector<unsigned char>& data) {
  auto tag=[&](size_t offset,const char* text) {return !std::memcmp(data.data()+offset,text,4);};
  auto le=[&](size_t offset,int bytes) {return little_endian(data.data()+offset,bytes);};
  if (data.size()<44 || !tag(0,"RIFF") || le(4,4)!=data.size()-8 || !tag(8,"WAVE") || !tag(12,"fmt "))
    invalid("Expected a RIFF/WAVE sample file");
  const size_t format_size=le(16,4);
  if (format_size>data.size()-20) invalid("Truncated WAV format chunk");
  auto wave=wave_sample_format(data.data()+20,format_size,false);
  const auto align=wave.format.channels*(wave.format.bits/8);
  for (size_t offset=20+format_size;offset<data.size();) {
    if (data.size()-offset<8) invalid("Truncated WAV chunk header");
    const size_t count=le(offset+4,4);
    const size_t remaining=data.size()-offset-8;
    if (count>remaining || (count&1)>remaining-count) invalid("Truncated WAV chunk");
    if (tag(offset,"data")) {
      if (wave.offset || !count || count%align) invalid("Invalid WAV sample extent");
      wave.offset=offset+8;
      wave.size=count;
    } else if (tag(offset,"fmt ")) invalid("Duplicate WAV format chunk");
    offset+=8+count+(count&1);
  }
  if (!wave.offset) invalid("Missing WAV sample data");
  return wave;
}
std::shared_ptr<MediaSnapshot> media_snapshot(NativeTask& task,const fs::path& source,bool png) {
  std::vector<unsigned char> data;
  std::ifstream wave_input;
  size_t sample_bytes=0;
  unsigned float_bytes=0;
  bool pad_wave=false;
  double seconds=0;
  if (png) data=read_media_file(source);
  else {
    constexpr size_t maximum=64u*1024*1024;
    wave_input.open(source,std::ios::binary|std::ios::ate);
    const auto end=wave_input.tellg();
    std::array<unsigned char,12> header{};
    if (!wave_input || end<44 || end>std::streamoff(maximum))
      invalid("Expected an entry-local PCM WAV of at most 64 MiB");
    const auto file_size=static_cast<size_t>(end);
    wave_input.seekg(0);
    if (!wave_input.read(reinterpret_cast<char*>(header.data()),12) ||
        std::memcmp(header.data(),"RIFF",4) || std::memcmp(header.data()+8,"WAVE",4) ||
        little_endian(header.data()+4,4)!=file_size-8) invalid("Invalid RIFF/WAVE header");
    size_t audio_position=0;
    std::array<unsigned char,40> format{};
    size_t format_size=0;
    unsigned chunks=0;
    for (size_t position=12;position<file_size;) {
      if (++chunks>16384) invalid("WAV chunk count exceeds the snapshot limit");
      if (!(chunks%128)) task.check();
      std::array<unsigned char,8> chunk{};
      wave_input.seekg(static_cast<std::streamoff>(position));
      if (file_size-position<chunk.size() || !wave_input.read(reinterpret_cast<char*>(chunk.data()),chunk.size()))
        invalid("Truncated WAV chunk header");
      const size_t count=little_endian(chunk.data()+4,4);
      const size_t payload=position+chunk.size();
      if (count>file_size-payload || (count&1)>file_size-payload-count) invalid("Truncated WAV chunk");
      if (!std::memcmp(chunk.data(),"fmt ",4)) {
        if (format_size || (count!=16 && count!=18 && count!=40)) invalid("Invalid WAV format chunk");
        if (!wave_input.read(reinterpret_cast<char*>(format.data()),count)) invalid("Truncated WAV format");
        format_size=count;
      } else if (!std::memcmp(chunk.data(),"data",4)) {
        if (audio_position || !count) invalid("Invalid WAV data chunk");
        audio_position=payload;
        sample_bytes=count;
      }
      position=payload+count+(count&1);
    }
    if (!format_size || !audio_position) invalid("WAV format or data chunk is missing");
    const auto wave=wave_sample_format(format.data(),format_size,true);
    const auto align=wave.format.channels*(wave.format.bits/8);
    if (sample_bytes%align) invalid("Invalid WAV sample extent");
    if (wave.floating) float_bytes=wave.format.bits/8;
    const auto frames=sample_bytes/align;
    const auto append_word=[&data](uint32_t value) {
      for (unsigned byte=0;byte<4;++byte) data.push_back(static_cast<unsigned char>(value>>(byte*8)));
    };
    pad_wave=sample_bytes%2!=0;
    data.insert(data.end(),{'R','I','F','F'});
    append_word(static_cast<uint32_t>(20+format_size+(wave.floating ? 12 : 0)+sample_bytes+pad_wave));
    data.insert(data.end(),{'W','A','V','E','f','m','t',' '});
    append_word(static_cast<uint32_t>(format_size));
    data.insert(data.end(),format.begin(),format.begin()+format_size);
    if (wave.floating) {
      data.insert(data.end(),{'f','a','c','t'});
      append_word(4);
      append_word(static_cast<uint32_t>(frames));
    }
    data.insert(data.end(),{'d','a','t','a'});
    append_word(static_cast<uint32_t>(sample_bytes));
    wave_input.seekg(static_cast<std::streamoff>(audio_position));
    seconds=double(frames)/wave.format.rate;
  }
  auto tag = [&](size_t off, const char* text) {return !std::memcmp(data.data()+off,text,4);};
  if (png) {
    auto be = [&](size_t off) {return (uint32_t(data[off])<<24) | (uint32_t(data[off+1])<<16) |
                                     (uint32_t(data[off+2])<<8) | data[off+3];};
    if (std::memcmp(data.data(),"\x89PNG\r\n\x1a\n",8) || be(8)!=13 || !tag(12,"IHDR") ||
        !be(16) || be(16)>512 || !be(20) || be(20)>512 || data[24]!=8 || (data[25]!=2 && data[25]!=6) ||
        data[26] || data[27] || data[28]) invalid("Expected an 8-bit RGB/RGBA PNG up to 512 by 512");
    size_t pos=33;
    bool pixels=false, end=false;
    while (data.size()-pos>=12) {
      auto n=be(pos);
      if (n>data.size()-pos-12) invalid("Truncated PNG chunk");
      if (tag(pos+4,"IDAT")) pixels=true;
      else if (tag(pos+4,"IEND") && !n && pos+12==data.size()) end=true;
      else invalid("Only PNG image-data chunks are supported");
      pos+=12+n;
    }
    if (!pixels || !end) invalid("Incomplete PNG");
  }
  auto snapshot=std::make_shared<MediaSnapshot>();
  auto dir=fs::temp_directory_path()/("reaweb-media-"+external_token());
#ifdef _WIN32
  const bool created = fs::create_directory(dir);
#else
  const bool created = ::mkdir(dir.c_str(), S_IRWXU) == 0;
#endif
  if (!created) throw Error("NATIVE_RESOURCE","Cannot allocate media snapshot");
  snapshot->directory=dir;
  snapshot->file=dir/(png ? "image.png" : "media.wav");
  snapshot->seconds=seconds;
  std::ofstream out(snapshot->file,std::ios::binary);
  out.write(reinterpret_cast<const char*>(data.data()),static_cast<std::streamsize>(data.size()));
  std::array<char,65536> chunk;
  while (sample_bytes && out) {
    task.check();
    const auto count=std::min(sample_bytes,chunk.size());
    if (!wave_input.read(chunk.data(),count))
      throw Error("NATIVE_RESOURCE","The source WAV changed while copying");
    if (float_bytes) {
      const uint32_t exponent=float_bytes==4 ? 0x7f800000u : 0x7ff00000u;
      const auto pixels=reinterpret_cast<const unsigned char*>(chunk.data());
      for (size_t i=float_bytes-4;i<count;i+=float_bytes)
        if ((little_endian(pixels+i,4)&exponent)==exponent) invalid("WAV contains non-finite samples");
    }
    out.write(chunk.data(),count);
    sample_bytes-=count;
  }
  if (pad_wave) out.put(0);
  out.close();
  if (!out) throw Error("NATIVE_RESOURCE","Cannot write media snapshot");
  return snapshot;
}


struct PeakExtra {
  Json handle;
  std::shared_ptr<std::vector<char>> buffer;
  std::vector<uint32_t> storage;
  int type = 0;
  size_t block_size = 0;
};

struct Slot {
  std::unique_ptr<ISimpleMediaDecoder> decoder;
  bool immutable_decoder=false;
  std::shared_ptr<NativeRegistration> registration;
  std::shared_ptr<MediaSnapshot> snapshot;
  std::shared_ptr<std::vector<char>> managed_buffer;
  std::optional<ReaWeb_NativeEncoderProfile> encoder_profile;
  PCM_source* editing = nullptr;
  WDL_VirtualWnd_BGCfg background{};
  std::unique_ptr<unsigned char[]> midi_storage;
  MSG message{};
  PCM_source_transfer_t audio{};
  PCM_source_peaktransfer_t peaks{};
  int peak_channels = 0;
  std::array<PeakExtra,2> peak_extras;
  size_t peak_extra_count = 0;
  bool legacy_spectral = false;
  std::vector<float> floats;
  std::vector<double> minimum;
  char* registered_text = nullptr;
  int registered_size = 0;
  int buffer_token = -1;
  decltype(sdk_realloc_cmd_clear) clear_buffer = nullptr;
  ~Slot() { if (buffer_token >= 0) clear_buffer(buffer_token); }
  double real = 0;
  float single = 0;
  signed char byte_value = 0;
  bool omitted_output = false;
  bool unknown_encoder = false;
  std::string property_type;
  int number = 0;
  std::array<int,2> number_pair{};
  unsigned int bits = 0;
  bool flag = false;
  INT64 wide = 0;
  GUID guid{};
  RECT rect{};
  std::string scoped;
  const char* text = nullptr;
  MediaItem_Take* take = nullptr;
  std::vector<char> buffer;
  std::shared_ptr<std::vector<char>> output_owner;
  std::vector<double> samples;
  std::vector<int> coordinates;
};

void register_text_buffer(NativeTask& task, Slot& slot) {
  slot.registered_text=slot.buffer.data();
  slot.registered_size=static_cast<int>(slot.buffer.size());
  auto add=reinterpret_cast<decltype(sdk_realloc_cmd_register_buf)>(task.host.native_function("realloc_cmd_register_buf"));
  slot.clear_buffer=reinterpret_cast<decltype(sdk_realloc_cmd_clear)>(task.host.native_function("realloc_cmd_clear"));
  slot.buffer_token=add(&slot.registered_text,&slot.registered_size);
  if (slot.buffer_token<0) throw Error("REGISTRATION_FAILED","Host refused text output buffer");
}

double finite(const Json& value) {
  if (!value.is_number() || !std::isfinite(value.get<double>())) invalid("Expected a finite number");
  return value.get<double>();
}
midi_quantize_mode_t midi_quantization(const Json& data,bool enabled) {
  midi_quantize_mode_t quant{};
  quant.doquant=enabled;
  quant.movemode=static_cast<char>(integer(data.value("movemode",Json(0)),-1,1));
  quant.sizemode=static_cast<char>(integer(data.value("sizemode",Json(0)),0,1));
  quant.quantstrength=static_cast<char>(integer(data.value("quantstrength",Json(100)),1,100));
  quant.quantamt=finite(data.value("quantamt",Json(0)));
  if (quant.quantamt<0 || (enabled && quant.quantamt==0)) invalid("Enabled MIDI quantization requires a positive QN grid");
  quant.swingamt=static_cast<char>(integer(data.value("swingamt",Json(0)),0,100));
  quant.range_min=static_cast<char>(integer(data.value("range_min",Json(0)),0,100));
  quant.range_max=static_cast<char>(integer(data.value("range_max",Json(100)),quant.range_min,100));
  return quant;
}
unsigned int uint32(const Json& value) {
  if (!value.is_number_integer() || value.get<double>() < 0 || value.get<double>() > UINT32_MAX)
    invalid("Expected an unsigned 32-bit integer");
  return value.get<unsigned int>();
}
INT64 wide_integer(const Json& v) {
  if (!v.is_object() || v.size()!=1 || !v.contains("int64") || !v["int64"].is_string()) invalid("Expected a decimal int64 object");
  auto& str = v["int64"].get_ref<const std::string&>();
  auto end = str.data()+str.size();
  INT64 value = 0;
  auto parsed = std::from_chars(str.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end) invalid("Invalid signed 64-bit integer");
  return value;
}
size_t native_size(const Json& v) {
  if (v.is_number_integer() && v.get<double>()>=0 && v.get<double>()<=9007199254740991.0 &&
      v.get<uint64_t>()<=SIZE_MAX) return static_cast<size_t>(v.get<uint64_t>());
  if (!v.is_object() || v.size()!=1 || !v.contains("uint64") || !v["uint64"].is_string())
    invalid("Expected a nonnegative safe integer or a decimal uint64 object");
  const auto& text=v["uint64"].get_ref<const std::string&>();
  const auto end=text.data()+text.size();
  size_t value=0;
  const auto parsed=std::from_chars(text.data(),end,value);
  if (parsed.ec!=std::errc{} || parsed.ptr!=end) invalid("Invalid size_t value");
  return value;
}
const std::string& string_arg(const Json& v) {
  if (!v.is_string()) invalid("Expected a UTF-8 string");
  const auto& s = v.get_ref<const std::string&>();
  if (s.size() >= 262144 || s.find('\0') != s.npos) invalid("Invalid native string");
  return s;
}
Json utf8(const char* ptr, size_t capacity = 262144) {
  if (!ptr) return nullptr;
  size_t n = 0;
  while (n < capacity && ptr[n]) ++n;
  if (n == capacity) throw Error("NATIVE_RESULT", "Unterminated or oversized host string");
  Json value = std::string(ptr, n);
  try { (void)value.dump(); }
  catch (const Json::type_error&) { throw Error("NATIVE_RESULT", "Host string contains invalid UTF-8"); }
  return value;
}
Json utf8_output(const std::vector<char>& buffer) {
  if (buffer.size()>1 && buffer.back()=='\0') {
    const char* begin=buffer.data();
    const char* end=begin+buffer.size()-1;
    const auto byte=[](char v) { return static_cast<unsigned char>(v); };
    const auto continuation=[&](char v) { return (byte(v)&0xc0)==0x80; };
    const char* prefix=end-1;
    while (prefix>begin && end-prefix<4 && continuation(*prefix)) --prefix;
    const auto lead=byte(*prefix);
    const int length=lead>=0xc2 && lead<=0xdf ? 2 : lead>=0xe0 && lead<=0xef ? 3 : lead>=0xf0 && lead<=0xf4 ? 4 : 0;
    const auto actual=end-prefix;
    if (length>actual && std::all_of(prefix+1,end,continuation) && std::find(begin,end,char(0))==end) {
      if (actual>1) {
        const auto second=byte(prefix[1]);
        if ((lead==0xe0 && second<0xa0) || (lead==0xed && second>=0xa0) ||
            (lead==0xf0 && second<0x90) || (lead==0xf4 && second>=0x90))
          throw Error("NATIVE_RESULT","Host string contains invalid UTF-8");
      }
      const std::string complete(begin,prefix);
      return utf8(complete.c_str(),complete.size()+1);
    }
  }
  return utf8(buffer.data(),buffer.size());
}
Json module_text(const char* text) {
  if (!text) return nullptr;
  size_t limit=4096;
#ifdef _WIN32
  MEMORY_BASIC_INFORMATION memory{};
  if (!VirtualQuery(text,&memory,sizeof(memory)) || memory.State!=MEM_COMMIT || memory.Type!=MEM_IMAGE ||
      (memory.Protect!=PAGE_READONLY && memory.Protect!=PAGE_EXECUTE_READ))
    throw Error("NATIVE_UNAVAILABLE","Source label storage is not verified");
  const auto offset=reinterpret_cast<uintptr_t>(text)-reinterpret_cast<uintptr_t>(memory.BaseAddress);
  limit=std::min(limit,memory.RegionSize-offset);
#else
  Dl_info module{};
  if (!dladdr(text,&module) || !module.dli_fbase)
    throw Error("NATIVE_UNAVAILABLE","Source label storage is not verified");
#endif
  return utf8(text,limit);
}
bool copy_host_memory(const void* source,void* destination,size_t bytes) {
#ifdef _WIN32
  SIZE_T copied=0;
  return ReadProcessMemory(GetCurrentProcess(),source,destination,bytes,&copied) && copied==bytes;
#elif defined(__APPLE__)
  mach_vm_size_t copied=0;
  return mach_vm_read_overwrite(mach_task_self(),reinterpret_cast<mach_vm_address_t>(source),bytes,
    reinterpret_cast<mach_vm_address_t>(destination),&copied)==KERN_SUCCESS && copied==bytes;
#else
  iovec local{destination,bytes},remote{const_cast<void*>(source),bytes};
  return process_vm_readv(getpid(),&local,1,&remote,1,0)==static_cast<ssize_t>(bytes);
#endif
}
bool guid_text(const std::string& s) {
  if (s.size() != 38 || s.front() != '{' || s.back() != '}') return false;
  for (size_t i = 1; i < 37; ++i) {
    if (i == 9 || i == 14 || i == 19 || i == 24) { if (s[i] != '-') return false; }
    else if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
  }
  return true;
}
Json guid_value(NativeTask& task, const GUID* id) {
  if (!id) return nullptr;
  char buf[64]{};
  auto f = reinterpret_cast<decltype(sdk_guidToString)>(task.host.native_function("guidToString"));
  if (!f) throw Error("NATIVE_UNAVAILABLE","Host GUID formatter is unavailable");
  f(id, buf);
  return utf8(buf, sizeof(buf));
}
void bytes(const Json& v, size_t count, Slot& slot) {
  if (!v.is_array() || v.size() != count) invalid("Byte array length must match its SDK size");
  slot.buffer.resize(std::max<size_t>(count, 1));
  for (size_t j = 0; j < count; ++j) slot.buffer[j] = static_cast<char>(integer(v[j], 0, 255));
}
std::shared_ptr<std::vector<char>> byte_buffer(NativeTask& task,const Json& handle,size_t required=0) {
  if (!handle.is_object() || handle.size()!=1 || !handle.contains("handle") || !handle["handle"].is_string())
    invalid("Expected a document-owned byte buffer handle");
  const auto entry=task.handles.registrations.find(handle["handle"].get_ref<const std::string&>());
  if (entry==task.handles.registrations.end() || entry->second->type!="buffer" || !entry->second->buffer)
    throw Error("INVALID_HANDLE","Expected a live document-owned byte buffer");
  if (entry->second->buffer->size()<required) invalid("Document buffer is smaller than the requested extent");
  return entry->second->buffer;
}
void validate_packed_midi(const char* data,size_t size) {
  for (size_t offset=0; offset<size;) {
    if (size-offset<9) invalid("Truncated MIDI record");
    uint32_t length=0;
    for (unsigned j=0;j<4;++j) length|=static_cast<uint32_t>(static_cast<unsigned char>(data[offset+5+j]))<<(8*j);
    offset+=9;
    if (length>size-offset) invalid("Invalid MIDI record length");
    offset+=length;
  }
}
struct BitmapPixels {
  LICE_pixel* bits;
  int width,height,stride;
  bool flipped;

  LICE_pixel* row(int y) const { return bits+stride*(flipped ? height-1-y : y); }
};

void validate_lice_clip(int x1,int y1,int x2,int y2,int left,int top,int right,int bottom) {
  const auto sdk_int=[](int64_t value) {
    if (value<INT32_MIN || value>INT32_MAX) invalid("Line clipping exceeds SDK integer geometry");
    return static_cast<int>(value);
  };
  const std::array<int,2> extent{sdk_int(int64_t(right)-left),sdk_int(int64_t(bottom)-top)};
  std::array<int,2> first{sdk_int(int64_t(x1)-left),sdk_int(int64_t(y1)-top)};
  std::array<int,2> second{sdk_int(int64_t(x2)-left),sdk_int(int64_t(y2)-top)};
  const auto outcode=[&](const std::array<int,2>& point) {
    int x=point[0]<0 ? 1 : (point[0]>=extent[0] ? 2 : 0);
    int y=point[1]<0 ? 4 : (point[1]>=extent[1] ? 8 : 0);
    return x|y;
  };
  // Preflight WDL's integer clipping order for edge cases. The host writes the actual endpoints.
  for (int retry=0;retry<=32;++retry) {
    const int a=outcode(first), b=outcode(second);
    if (!(a|b) || (a&b)) break;
    const int code=a ? a : b;
    const int axis=code&12 ? 1 : 0, other=1-axis;
    const int bound=code&(axis ? 8 : 2) ? sdk_int(int64_t(extent[axis])-1) : 0;
    const int along=sdk_int(int64_t(second[axis])-first[axis]);
    const int across=sdk_int(int64_t(second[other])-first[other]);
    const int distance=sdk_int(int64_t(bound)-first[axis]);
    const double projected=std::trunc(double(across)*distance/along);
    if (!std::isfinite(projected) || projected<INT32_MIN || projected>INT32_MAX)
      invalid("Line clipping extrapolation exceeds SDK integer geometry");
    const int coordinate=sdk_int(int64_t(first[other])+static_cast<int64_t>(projected));
    auto& end=a ? first : second;
    end[axis]=bound;
    end[other]=coordinate;
  }
  for (const auto point : {first,second}) {
    sdk_int(int64_t(point[0])+left);
    sdk_int(int64_t(point[1])+top);
  }
}

void validate_lice_multiply_add(NativeTask& task, LICE_IBitmap* bitmap, int64_t scaling,
                                int x, int y, int width, int height,
                                const std::array<float,4>& scales, const std::array<float,4>& offsets) {
  const auto fits=[](int64_t value) { return value>=INT32_MIN && value<=INT32_MAX; };
  const auto fixed=[](float coefficient) {
    const double value=std::trunc(static_cast<double>(coefficient)*256.0);
    if (value<INT32_MIN || value>INT32_MAX) invalid("LICE coefficient exceeds the fixed-point range");
    return static_cast<int64_t>(value);
  };
  std::array<int64_t,4> factors{}, additions{};
  std::array<bool,4> inspect{};
  for (size_t channel=0;channel<factors.size();++channel) {
    factors[channel]=fixed(scales[channel]);
    additions[channel]=fixed(offsets[channel]);
    inspect[channel]=!fits(255*factors[channel]) || !fits(255*factors[channel]+additions[channel]);
  }
  if (std::none_of(inspect.begin(),inspect.end(),[](bool needed){return needed;})) return;

  const auto scaled_extent=[&](int value) { return scaling>0 ? value*scaling/256 : int64_t(value); };
  const auto bitmap_width=scaled_extent(bitmap->getWidth()), bitmap_height=scaled_extent(bitmap->getHeight());
  const auto left=std::clamp(scaled_extent(x),int64_t(INT32_MIN),int64_t(INT32_MAX));
  const auto top=std::clamp(scaled_extent(y),int64_t(INT32_MIN),int64_t(INT32_MAX));
  const auto right=std::min(left+scaled_extent(width),bitmap_width);
  const auto bottom=std::min(top+scaled_extent(height),bitmap_height);
  auto bits=bitmap->getBits();
  if (!bits || right<=std::max<int64_t>(0,left) || bottom<=std::max<int64_t>(0,top)) return;
  const auto stride=bitmap->getRowSpan();
  if (stride<bitmap_width || bitmap_height>INT32_MAX || uint64_t(stride)*bitmap_height>PTRDIFF_MAX/sizeof(LICE_pixel))
    invalid("Invalid LICE bitmap storage extent");
  const bool flipped=bitmap->isFlipped();
  constexpr std::array<int,4> byte_index{LICE_PIXEL_R,LICE_PIXEL_G,LICE_PIXEL_B,LICE_PIXEL_A};
  for (auto row=std::max<int64_t>(top,0);row<bottom;++row) {
    task.check();
    const auto* pixels=bits+stride*(flipped ? bitmap_height-1-row : row);
    for (auto column=std::max<int64_t>(left,0);column<right;++column) {
      const auto* channels=reinterpret_cast<const LICE_pixel_chan*>(pixels+column);
      for (size_t channel=0;channel<factors.size();++channel) {
        if (!inspect[channel]) continue;
        const auto product=channels[byte_index[channel]]*factors[channel];
        if (!fits(product) || !fits(product+additions[channel]))
          invalid("LICE channel arithmetic exceeds the fixed-point range");
      }
    }
  }
}

uint64_t bitmap_pixel_budget(const NativeTask& task) {
  return uint64_t(task.access&512 ? 256 : 64)*1024*1024/sizeof(LICE_pixel);
}

bool account_system_bitmap_allocation(NativeTask& task,uint64_t pixels) {
  // Only discount host allocation time up to one document budget per task.
  if (pixels<=4*1024*1024 || pixels>bitmap_pixel_budget(task)-task.bitmap_allocation_host_pixels) return false;
  task.check();
  task.bitmap_allocation_host_pixels+=pixels;
  return true;
}

int bitmap_physical_extent(int logical,intptr_t scale) {
  return scale>0 ? static_cast<int>((int64_t(logical)*scale)>>8) : logical;
}

BitmapPixels bitmap_pixels(NativeTask& task,LICE_IBitmap* bitmap,void* bits) {
  auto w=reinterpret_cast<decltype(sdk_LICE__GetWidth)>(task.host.native_function("LICE__GetWidth"));
  auto h=reinterpret_cast<decltype(sdk_LICE__GetHeight)>(task.host.native_function("LICE__GetHeight"));
  auto stride=reinterpret_cast<decltype(sdk_LICE__GetRowSpan)>(task.host.native_function("LICE__GetRowSpan"));
  auto flipped=reinterpret_cast<decltype(sdk_LICE__IsFlipped)>(task.host.native_function("LICE__IsFlipped"));
  if (!w || !h || !stride || !flipped || !bits) throw Error("NATIVE_UNAVAILABLE","Host bitmap storage is unavailable");
  const int logical_width=w(bitmap), logical_height=h(bitmap);
  if (logical_width<1 || logical_height<1) invalid("Bitmap has no drawable extent");
  const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
  BitmapPixels view{static_cast<LICE_pixel*>(bits),bitmap_physical_extent(logical_width,scale),
    bitmap_physical_extent(logical_height,scale),stride(bitmap),flipped(bitmap)};
  if (view.width<1 || view.height<1 || view.stride<view.width ||
      uint64_t(view.stride)*view.height>bitmap_pixel_budget(task))
    invalid("Invalid host bitmap dimensions");
  return view;
}

uint64_t check_bitmap_allocation(const NativeTask& task,const NativeHandles::Object* replacing,int width,int height,
                                 bool system_bitmap=false,std::optional<int> requested_scale={}) {
  const auto bitmap_pixels_limit=bitmap_pixel_budget(task);
  const auto bitmap=replacing ? static_cast<LICE_IBitmap*>(replacing->address) : nullptr;
  const auto scale=requested_scale ? *requested_scale : bitmap ? bitmap->Extended(LICE_EXT_GET_SCALING,nullptr) : 0;
  if (width>static_cast<int>(bitmap_pixels_limit) || height>static_cast<int>(bitmap_pixels_limit))
    invalid("Bitmap dimensions exceed the allocation limit");
  if (scale>0 && std::max(std::abs(int64_t(width)),std::abs(int64_t(height)))>INT32_MAX/scale)
    invalid("System bitmap scaling exceeds WDL integer arithmetic");
  if (width<0 || height<0) {
    if (system_bitmap || (bitmap && (replacing->system_bitmap || bitmap->getDC()))) {
      const int64_t extent_limit=static_cast<int64_t>(bitmap_pixels_limit);
      if (width< -extent_limit || height< -extent_limit)
        invalid("Empty system bitmap dimensions exceed the coordinate range");
      const int64_t stride=(int64_t(bitmap_physical_extent(width,scale))+3)&~int64_t(3);
#ifdef _WIN32
      const int rows=bitmap_physical_extent(height,scale);
      if (bitmap && bitmap->getBits() && stride && rows && stride<=bitmap->getRowSpan())
        return replacing->bitmap_reserved_pixels;
      return 0;
#else
      if (scale<=0 && (!bitmap || !bitmap->getBits() || !stride || !height ||
                       stride>bitmap->getRowSpan())) return 0;
      invalid("Unsupported negative system bitmap dimensions");
#endif
    }
    const auto stride=std::abs(int64_t(width))+3;
    const auto rows=std::max<int64_t>(1,std::abs(int64_t(height)));
    if (replacing && stride>INT32_MAX/rows)
      invalid("Empty bitmap dimensions exceed WDL integer arithmetic");
    return 0;
  }
  const auto area=[](int w,int h) { return (uint64_t(w)+3u)/4u*4u*uint64_t(h); };
  auto requested=area(bitmap_physical_extent(width,scale),bitmap_physical_extent(height,scale));
  if (requested && replacing && replacing->bitmap_reserved_pixels) {
    const auto fits=width<=bitmap->getWidth() && height<=bitmap->getHeight();
    requested=std::max(replacing->bitmap_reserved_pixels,requested+(fits || bitmap->getDC() ? 0 : requested/4));
  }
  if (requested>bitmap_pixels_limit) throw Error("HANDLE_LIMIT","Document bitmap allocation budget exceeded");
  uint64_t total=requested;
  for (const auto& entry:task.handles.objects) {
    const auto& object=entry.second;
    if (object.type!="LICE_IBitmap*" || &object==replacing || !task.handles.resources.count(entry.first)) continue;
    const auto bitmap=static_cast<LICE_IBitmap*>(object.address);
    total+=std::max(object.bitmap_reserved_pixels,
      uint64_t(std::max(0,bitmap->getRowSpan()))*
      std::max(0,bitmap_physical_extent(bitmap->getHeight(),bitmap->Extended(LICE_EXT_GET_SCALING,nullptr))));
    if (total>bitmap_pixels_limit) throw Error("HANDLE_LIMIT","Document bitmap allocation budget exceeded");
  }
  return requested;
}

void validate_logical_bitmap_rect(LICE_IBitmap* bitmap,int64_t x,int64_t y,int w,int h,intptr_t scale) {
  if (scale<=0 || scale>=256) return;
  const auto left=std::max<int64_t>(0,x), top=std::max<int64_t>(0,y);
  const auto right=std::min<int64_t>(bitmap->getWidth(),x+w);
  const auto bottom=std::min<int64_t>(bitmap->getHeight(),y+h);
  if (right<=left || bottom<=top) return;
  // These primitives clip to logical dimensions. A flipped bitmap starts at the logical last row.
  const auto row_end=bitmap->isFlipped() ? bitmap->getHeight()-top : bottom;
  if (right>bitmap_physical_extent(bitmap->getWidth(),scale) ||
      row_end>bitmap_physical_extent(bitmap->getHeight(),scale))
    invalid("Logical raster footprint exceeds the scaled bitmap storage");
}

bool safe_lice_blend_gain(int blend,float alpha,bool source_alpha) {
  const double gain=std::trunc(double(alpha)*256);
  switch (blend) {
    case LICE_BLIT_MODE_COPY:
    case LICE_BLIT_MODE_ADD:
    case LICE_BLIT_MODE_DODGE: {
      // Source alpha multiplies the gain by up to 256 before blending.
      constexpr int byte_limit=INT32_MAX/255;
      const int bias=blend==LICE_BLIT_MODE_COPY ? 256 : 0;
      return source_alpha ? gain>=INT32_MIN/256 && gain<=INT32_MAX/256 :
                            gain>=bias-byte_limit && gain<=bias+byte_limit;
    }
    // For a zero source channel and a destination of 255, both signed extremes must fit.
    case LICE_BLIT_MODE_MUL: return gain>=-32640 && gain<=33152;
    // Overlay's largest intermediate product is 255 * 128 * the quantized gain.
    case LICE_BLIT_MODE_OVERLAY: return std::abs(gain)<=INT32_MAX/(255*128);
    // After one hue wrap, WDL's HSV-to-RGB product can reach its signed lower bound.
    case LICE_BLIT_MODE_HSVADJ: return gain>=-44547 && gain<=44546;
    default: return std::abs(alpha)<=(source_alpha?32767:32768);
  }
}

bool owned_system_bitmap(const NativeTask& task,LICE_IBitmap* bitmap) {
  for (const auto& [token,obj]:task.handles.objects)
    if (obj.address==bitmap && obj.system_bitmap && task.handles.resources.count(token)) return true;
  return false;
}

bool safe_scaled_source_alpha_gain(NativeTask& task,LICE_IBitmap* dest,LICE_IBitmap* source,int mode,float alpha) {
  const int blend=mode&LICE_BLIT_MODE_MASK;
  const int filter=mode&LICE_BLIT_FILTER_MASK;
  if (!(mode&LICE_BLIT_USE_ALPHA) || (filter!=LICE_BLIT_FILTER_NONE && filter!=LICE_BLIT_FILTER_BILINEAR) ||
      blend>LICE_BLIT_MODE_DODGE || source==dest) return false;
  const auto scale=source->Extended(LICE_EXT_GET_SCALING,nullptr);
  const auto dest_scale=dest->Extended(LICE_EXT_GET_SCALING,nullptr);
  const bool scaled=scale>0 || dest_scale>0;
  if (scaled && (mode&LICE_BLIT_IGNORE_SCALING)) return false;
  const auto readable=[&](LICE_IBitmap* bitmap,auto drawing_scale) {
    if (drawing_scale<=0 && !bitmap->getDC()) return true;
    return owned_system_bitmap(task,bitmap);
  };
  if (!readable(source,scale) || !readable(dest,dest_scale)) return false;
  const double gain=std::trunc(double(alpha)*256);
  if (gain<INT32_MIN || gain>INT32_MAX) return false;
  const auto source_bits=source->getBits(), dest_bits=dest->getBits();
  if (!source_bits || !dest_bits) return false;
  const auto source_view=bitmap_pixels(task,source,source_bits);
  const auto dest_view=bitmap_pixels(task,dest,dest_bits);
  const auto a=reinterpret_cast<uintptr_t>(source_bits), b=reinterpret_cast<uintptr_t>(dest_bits);
  const auto source_bytes=uint64_t(source_view.height)*source_view.stride*sizeof(LICE_pixel);
  const auto dest_bytes=uint64_t(dest_view.height)*dest_view.stride*sizeof(LICE_pixel);
  if (a<=b ? b-a<source_bytes : a-b<dest_bytes) return false;
  // Bilinear sampling and the normalized reduction kernel bound alpha by the source maximum.
  int highest_alpha=0;
  for (int y=0;y<source_view.height;++y) {
    task.check();
    const auto* row=source_view.row(y);
    for (int x=0;x<source_view.width;++x) highest_alpha=std::max(highest_alpha,int(LICE_GETA(row[x])));
    if (highest_alpha==255) return false;
  }
  const double product=gain*(highest_alpha+1);
  return product>=INT32_MIN && product<=INT32_MAX &&
    safe_lice_blend_gain(blend,static_cast<float>(std::trunc(product/256)/256),false);
}

void check_scaled_blit(LICE_IBitmap* dest,LICE_IBitmap* source,int x,int y,int w,int h,
                       double sx,double sy,double sw,double sh,int mode,bool allow_wide_reverse=false) {
  if (!dest || !source || !w || !h) return;
  const auto unscaled=[](LICE_IBitmap* bmp){ return bmp->Extended(LICE_EXT_GET_SCALING,nullptr)<=0; };
  const auto near_pixel=[](double value){ return std::abs(value-std::floor(value+0.5))<0.03; };
  const auto extent=[](double start,double length){ return std::max({std::abs(start),std::abs(length),std::abs(start+length)}); };
  if (sw==1 && sh==1 && w>0 && h>0 && (w>2 || h>2) && unscaled(dest) && unscaled(source) &&
      source->getBits() && sx>=0 && sx<source->getWidth() && sy>=0 && sy<source->getHeight() && x>=0 && y>=0 &&
      int64_t(x)+w<=INT32_MAX && int64_t(y)+h<=INT32_MAX) return;
  const bool physical=(mode&LICE_BLIT_IGNORE_SCALING) || (unscaled(dest) && unscaled(source));
  if (w>0 && h>0 && physical && std::abs(sw-w)<0.001 && std::abs(sh-h)<0.001 &&
      ((mode&LICE_BLIT_FILTER_MASK)!=LICE_BLIT_FILTER_BILINEAR || (near_pixel(sx) && near_pixel(sy))) &&
      std::max({extent(x,w),extent(y,h),extent(sx,sw),extent(sy,sh)})<=16*1024*1024) return;
  const auto scale=[mode](LICE_IBitmap* bitmap) -> double {
    const auto value=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
    return value>0 && !(mode&LICE_BLIT_IGNORE_SCALING) ? double(value)/256 : 1;
  };
  const double ds=scale(dest), ss=scale(source);
  const auto dest_scale=dest->Extended(LICE_EXT_GET_SCALING,nullptr);
  const auto source_scale=source->Extended(LICE_EXT_GET_SCALING,nullptr);
  const auto axis=[&](int logical_start,int logical_length,double logical_source,double logical_span,int physical_extent,int dest_extent) {
    auto start=static_cast<int64_t>(logical_start*ds), length=static_cast<int64_t>(logical_length*ds);
    auto src_start=static_cast<float>(logical_source*ss), src_length=static_cast<float>(logical_span*ss);
    if (!std::isfinite(src_start) || !std::isfinite(src_length) ||
        std::max({std::abs(start),std::abs(length),std::abs(start+length)})>INT32_MAX/256)
      invalid("Scaled blit geometry exceeds WDL fixed-point arithmetic");
    if (!length) {
      if (extent(src_start,src_length)>=32760) invalid("Collapsed scaled blit exceeds the source range");
      return;
    }
    // WDL flips the source span when it normalizes a negative destination extent.
    if (length<0) {
      start+=length;
      length=-length;
      src_start+=src_length;
      src_length=-src_length;
    }
    if (!std::isfinite(src_start) || extent(src_start,src_length)>INT32_MAX/4)
      invalid("Scaled blit geometry exceeds WDL fixed-point arithmetic");
    const auto [first,last]=std::minmax({src_start,src_start+src_length});
    const bool wide_origin=first>=0 && last<=physical_extent &&
      (src_length!=0 || first<physical_extent) && last-first<32760;
    const int64_t low=std::min<int64_t>(start,int64_t(start)+length), high=std::max<int64_t>(start,int64_t(start)+length);
    const auto visible=std::max<int64_t>(0,std::min<int64_t>(high,dest_extent)-std::max<int64_t>(low,0));
    const double advance=src_length/static_cast<float>(length);
    const double signed_step=std::floor(advance*65536.0);
    const double fixed_step=std::abs(signed_step);
    const double visible_origin=src_start-static_cast<float>(std::min<int64_t>(0,start)*advance);
    const double origin_fixed=std::floor(visible_origin*65536.0);
    if (std::abs(advance)>=32760 && visible>0 && extent(logical_source,logical_span)<=INT32_MAX/4 &&
        signed_step>=INT32_MIN && signed_step<=INT32_MAX) {
      constexpr double unit=65536.;
      const double source_end=physical_extent*unit;
      double sample=origin_fixed, count=static_cast<double>(visible);
      if (signed_step>0) {
        // WDL trims forward samples in fixed point before constructing the integer cursor.
        const double skipped=sample<0 ? std::ceil(-sample/signed_step) : 0.;
        count-=skipped;
        sample+=skipped*signed_step;
        if (count>0 && sample+signed_step*(count-1)>=source_end)
          count=std::min(count,std::trunc((source_end-unit-sample)/signed_step));
      }
      const bool wide_reverse=allow_wide_reverse && signed_step<0 && count>1;
      const double last_sample=sample+signed_step*(count-1);
      const double sample_limit=wide_reverse ? std::min<double>(physical_extent,std::trunc(src_start+0.999999))*unit : source_end;
      if ((count==1 || wide_reverse) && std::min(sample,last_sample)>=0 && std::max(sample,last_sample)<sample_limit) {
        const double base=std::max(0.,std::trunc((sample+std::min(0.,signed_step*count))/unit));
        const double cursor=sample-base*unit;
        if (base<physical_extent && cursor>=0 && cursor<=INT32_MAX &&
            cursor+signed_step*count>=INT32_MIN && cursor+signed_step*count<=INT32_MAX)
          return;
      }
    }
    // The forward sampler clips both source boundaries before fixed-point drawing.
    const bool forward_clips=src_length>0 && visible_origin<=physical_extent;
    const bool reverse_edge=src_length<0 && visible_origin>=0 && visible_origin<=physical_extent &&
      visible_origin<32759;
    const double reverse_base=std::max(0.,std::trunc((origin_fixed+signed_step*visible)/65536.0));
    const double reverse_relative=origin_fixed-reverse_base*65536.0;
    const bool reverse_right=src_length<0 && visible>0 && visible_origin>physical_extent &&
      reverse_base<physical_extent && reverse_relative<=INT32_MAX &&
      reverse_relative+signed_step*visible>=INT32_MIN;
    const bool clipped=(forward_clips || reverse_right ||
      (src_length!=0 && last<=physical_extent && (first>=0 || reverse_edge))) &&
      fixed_step*visible<32760*65536.0;
    if (extent(logical_source,logical_span)>INT32_MAX/4 ||
        (!wide_origin && !clipped && extent(src_start,src_length)>=32760) ||
        std::abs(advance)>=32760)
      invalid("Scaled blit geometry exceeds WDL fixed-point arithmetic");
  };
  axis(x,w,sx,sw,bitmap_physical_extent(source->getWidth(),source_scale),bitmap_physical_extent(dest->getWidth(),dest_scale));
  axis(y,h,sy,sh,bitmap_physical_extent(source->getHeight(),source_scale),bitmap_physical_extent(dest->getHeight(),dest_scale));
}
void output_buffer(const Json& v, const Json& p, const Json& args, size_t i, Slot& slot) {
  size_t capacity = p.contains("fixedCapacity") ? p.at("fixedCapacity").get<int>() : integer(args.at(i+1), 1, 262144);
  slot.buffer.resize(capacity);
  if (p["direction"] == "inout" && !v.is_null()) {
    const auto& text = string_arg(v);
    if (text.size() >= capacity) invalid("Text exceeds buffer capacity");
    std::copy(text.begin(), text.end(), slot.buffer.begin());
  } else if (!v.is_null()) invalid("Output parameters require a null placeholder");
}

std::string app_path(const fs::path& root, const std::string& input) {
  auto path = fs::u8path(input);
  if (root.empty() || input.empty() || path.has_root_path() || input.find_first_of("\\:*?\"<>|") != input.npos)
    invalid("Expected an entry-relative path");
  auto target = root;
  for (const auto& component : path) {
    auto part = component.u8string();
    if (part.empty() || part == ".") continue;
    if (part.front() == '.' || part.back() == '.' || part.back() == ' ' ||
        std::any_of(part.begin(), part.end(), [](unsigned char c){ return c < 32; }))
      invalid("Invalid app path component");
#ifdef _WIN32
    auto base = part.substr(0, part.find('.'));
    std::transform(base.begin(), base.end(), base.begin(), [](unsigned char c){return static_cast<char>(std::toupper(c));});
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
        base == "CONIN$" || base == "CONOUT$" ||
        ((base.rfind("COM",0)==0 || base.rfind("LPT",0)==0) &&
         (base.substr(3).find_first_not_of("0123456789")==std::string::npos || base.substr(3)==u8"¹" ||
          base.substr(3)==u8"²" || base.substr(3)==u8"³"))) invalid("Device path unavailable");
#endif
    target /= component;
    std::error_code ec;
    if (fs::weakly_canonical(target, ec) != target || ec) invalid("Linked app path unavailable");
  }
  return target.u8string();
}

int bounded_field(const Json& obj, const char* key, int lo, int hi) {
  if (!obj.is_object() || !obj.contains(key)) invalid(std::string("Expected field ") + key);
  return integer(obj.at(key), lo, hi);
}
double peak_rate(const Json& obj,double maximum=768000) {
  if (!obj.is_object() || !obj.contains("rate")) invalid("Expected a peak rate");
  const double rate=finite(obj.at("rate"));
  if (rate<1 || rate>maximum) invalid("Invalid peak rate");
  return rate;
}
double time_field(const Json& obj) {
  const double start = finite(obj.value("start", 0.0));
  if (std::abs(start) > 864000) invalid("Invalid block start time");
  return start;
}
void audio_block(const Json& v, Slot& slot, bool floats, NativeTask* task=nullptr) {
  auto& a = slot.audio;
  a.nch = bounded_field(v,"channels",1,64);
  a.samplerate = bounded_field(v,"rate",1,768000);
  a.time_s = time_field(v);
  if (!v.contains("samples")) invalid("Expected interleaved PCM samples");
  const auto& samples=v.at("samples");
  const auto decode=[&](auto& output) {
    using Sample=typename std::decay_t<decltype(output)>::value_type;
    if (task && samples.is_object() && samples.contains("buffer")) {
      const auto frames=bounded_field(samples,"frames",1,INT32_MAX);
      const auto buffer=byte_buffer(*task,samples.at("buffer"));
      if (static_cast<size_t>(frames)>buffer->size()/sizeof(Sample)/a.nch)
        invalid("Document PCM buffer is smaller than the requested frame count");
      const auto size=static_cast<size_t>(frames)*a.nch;
      output.resize(size);
      std::memcpy(output.data(),buffer->data(),size*sizeof(Sample));
      if (std::any_of(output.begin(),output.end(),[](Sample sample){return !std::isfinite(sample) || std::abs(sample)>64;}))
        invalid("PCM sample outside supported range");
    } else {
      if (!samples.is_array() || samples.empty() || samples.size()>8192 || samples.size()%a.nch)
        invalid("Invalid PCM sample extent");
      output.reserve(samples.size());
      for (const auto& value:samples) {
        const auto sample=finite(value);
        if (std::abs(sample)>64) invalid("PCM sample outside supported range");
        output.push_back(static_cast<Sample>(sample));
      }
    }
    a.length=a.samples_out=static_cast<int>(output.size())/a.nch;
  };
  if (floats) decode(slot.floats);
  else decode(slot.samples);
  a.samples = floats ? reinterpret_cast<ReaSample*>(slot.floats.data()) : slot.samples.data();
}
class MemoryDecoder final : public ISimpleMediaDecoder {
  std::shared_ptr<const std::vector<ReaSample>> samples_;
  std::string filename_;
  int channels_,rate_,bits_=64;
  INT64 position_=0;
  bool open_=true;
public:
  explicit MemoryDecoder(Slot& slot) : samples_(std::make_shared<const std::vector<ReaSample>>(std::move(slot.samples))),
    channels_(slot.audio.nch),rate_(static_cast<int>(slot.audio.samplerate)) {}
  explicit MemoryDecoder(std::string filename) : filename_(std::move(filename)) {
    const auto data=read_media_file(fs::u8path(filename_));
    const auto tag=little_endian(data.data()+20,2);
    const auto wave=tag==1 ? SampleWave{canonical_wave(data.data(),data.size()),44,data.size()-44,
                                        static_cast<int>(little_endian(data.data()+34,2)),false} : sample_wave(data);
    channels_=wave.format.channels; rate_=wave.format.rate; bits_=wave.valid_bits;
    auto samples=std::make_shared<std::vector<ReaSample>>();
    const int width=wave.format.bits/8;
    samples->reserve(wave.size/width);
    for (size_t offset=wave.offset;offset<wave.offset+wave.size;offset+=width) {
      const auto* bytes=data.data()+offset;
      double value;
      if (!wave.floating) {
        const int64_t sign=int64_t{1}<<(wave.format.bits-1);
        const int64_t raw=little_endian(bytes,width);
        const int padding=wave.format.bits-wave.valid_bits;
        if (raw&((int64_t{1}<<padding)-1)) invalid("Nonzero extensible WAV sample padding");
        value=static_cast<double>(raw<sign ? raw : raw-2*sign)/static_cast<double>(sign);
      } else if (width==4) {
        const auto raw=little_endian(bytes,4);
        float sample;
        std::memcpy(&sample,&raw,sizeof(sample));
        value=sample;
      } else {
        const uint64_t raw=little_endian(bytes,4)|(uint64_t(little_endian(bytes+4,4))<<32);
        std::memcpy(&value,&raw,sizeof(value));
      }
      if (!std::isfinite(value) || std::abs(value)>64) invalid("PCM sample outside supported range");
      samples->push_back(value);
    }
    samples_=std::move(samples);
  }
  ISimpleMediaDecoder* Duplicate() override { return new MemoryDecoder(*this); }
  void Open(const char* filename,int,int,int) override {
    open_=filename_.empty() || !filename || filename_==filename;
    position_=0;
  }
  void Close(bool) override { open_=false; }
  const char* GetFileName() override { return filename_.c_str(); }
  const char* GetType() override { return "REAWEBPCM"; }
  void GetInfoString(char* buf,int size,char* title,int title_size) override {
    if (buf && size>0) std::snprintf(buf,size,"%d Hz, %d channels",rate_,channels_);
    if (title && title_size>0) std::snprintf(title,title_size,"%s",filename_.empty() ? "Memory PCM" : "WAV snapshot");
  }
  bool IsOpen() override { return open_; }
  int GetNumChannels() override { return channels_; }
  int GetBitsPerSample() override { return bits_; }
  double GetSampleRate() override { return rate_; }
  INT64 GetLength() override { return samples_->size()/channels_; }
  INT64 GetPosition() override { return position_; }
  void SetPosition(INT64 pos) override { position_=std::clamp<INT64>(pos,0,GetLength()); }
  int ReadSamples(ReaSample* buf,int length) override {
    if (!open_ || !buf || length<=0) return 0;
    int count=static_cast<int>(std::min<INT64>(length,GetLength()-position_));
    std::copy_n(samples_->data()+position_*channels_,count*channels_,buf);
    position_+=count;
    return count;
  }
};
void peak_block(NativeTask& task,const Json& v, Slot& slot) {
  auto& b = slot.peaks;
  b.nchpeaks = bounded_field(v,"channels",1,64);
  slot.peak_channels=b.nchpeaks;
  b.peakrate = peak_rate(v);
  b.numpeak_points = bounded_field(v,"points",1,8192 / b.nchpeaks);
  b.start_time = time_field(v);
  b.samplerate=finite(v.value("sampleRate",Json(0)));
  if (b.samplerate<0 || b.samplerate>768000) invalid("Invalid peak sample-rate hint");
  const auto include_min=v.value("includeMin",Json(true));
  if (!include_min.is_boolean()) invalid("Expected a boolean includeMin");
  slot.samples.resize(b.numpeak_points*b.nchpeaks);
  b.peaks = slot.samples.data();
  if (include_min==true) {
    slot.minimum.resize(slot.samples.size());
    b.peaks_minvals=slot.minimum.data();
  }
  const auto add_extra=[&](size_t index,int type,const Json& handle) {
    if (type!=PEAKINFO_EXTRADATA_SPECTRAL1 && type!=PEAKINFO_EXTRADATA_SPECTROGRAM1 &&
        type!=PEAKINFO_EXTRADATA_SPECTROGRAM2 && type!=PEAKINFO_EXTRADATA_LOUDNESS_RAW &&
        type!=PEAKINFO_EXTRADATA_MIDITEXT)
      invalid("Unsupported peak extra type");
    auto& extra=slot.peak_extras[index];
    extra.type=type;
    extra.block_size=PCM_source_peaktransfer_t::extra_blocksize(type);
    const size_t bytes=slot.samples.size()*extra.block_size;
    extra.buffer=byte_buffer(task,handle,bytes);
    extra.handle=handle;
    if (index && extra.buffer==slot.peak_extras[0].buffer)
      invalid("Peak extra buffers must be distinct");
    extra.storage.resize((bytes+sizeof(uint32_t)-1)/sizeof(uint32_t));
    if (!index) {
      b.extra_requested_data_type=type;
      b.extra_requested_data=extra.storage.data();
    } else {
      b.extra_requested_data_type2=type;
      b.extra_requested_data2=extra.storage.data();
    }
  };
  const auto extras=v.find("extras");
  if (const auto spectral=v.find("spectral");spectral!=v.end()) {
    if (extras!=v.end()) invalid("Specify either spectral or extras for a peak request");
    slot.legacy_spectral=true;
    slot.peak_extra_count=1;
    add_extra(0,PEAKINFO_EXTRADATA_SPECTRAL1,*spectral);
  } else if (extras!=v.end()) {
    if (!extras->is_array() || extras->size()>slot.peak_extras.size()) invalid("Expected up to two peak extras");
    slot.peak_extra_count=extras->size();
    for (size_t index=0;index<slot.peak_extra_count;++index) {
      const auto& extra=extras->at(index);
      if (extra.is_null()) continue;
      if (!extra.is_object() || !extra.contains("type") || !extra.contains("buffer"))
        invalid("Expected a peak extra type and buffer");
      const auto& type=string_arg(extra.at("type"));
      if (type.size()!=1) invalid("Expected a one-character peak extra type");
      add_extra(index,static_cast<unsigned char>(type[0]),extra.at("buffer"));
    }
  }
}

Json filter_list(const char* ptr) {
  if (!ptr) return nullptr;
  Json list = Json::array();
  size_t remaining = 65536;
  while (remaining && *ptr) {
    auto item = utf8(ptr, remaining);
    auto len = item.get_ref<const std::string&>().size()+1;
    list.push_back(std::move(item));
    remaining -= len;
    ptr += len;
  }
  if (!remaining) throw Error("NATIVE_RESULT","Unterminated SDK filter list");
  return list;
}


MIDI_event_t* midi_event(const Json& v,Slot& slot) {
    if (!v.is_object()) invalid("Expected a MIDI event with frameOffset and bytes");
    const auto& data=v.at("bytes");
    if (!data.is_array() || data.empty() || data.size()>65536) invalid("Invalid MIDI packet extent");
    slot.midi_storage=std::make_unique<unsigned char[]>(std::max(sizeof(MIDI_event_t),offsetof(MIDI_event_t,midi_message)+data.size()));
    auto event=new(slot.midi_storage.get()) MIDI_event_t{};
    event->frame_offset=integer(v.at("frameOffset"),0,INT32_MAX);
    event->size=static_cast<int>(std::max<size_t>(3,data.size()));
    auto payload=slot.midi_storage.get()+offsetof(MIDI_event_t,midi_message);
    for (size_t j=0;j<data.size();++j) payload[j]=static_cast<unsigned char>(integer(data[j],0,255));
    return event;
}

template<class T> T decode(NativeTask& task, const Json& args, const Json& p, size_t i, Slot& slot) {
  const Json& v = args[i];
  if constexpr (std::is_same_v<T,HINSTANCE>) {
    if (p.value("encoding","")=="resource-module") {
      if (v.is_null()) return nullptr;
#ifdef _WIN32
      return static_cast<T>(published_native_object(task,v,REAWEB_NATIVE_RESOURCE_MODULE,"nativeModule"));
#else
      throw Error("API_UNAVAILABLE","External module resources require Windows");
#endif
    }
  }
  if constexpr (std::is_pointer_v<T>) {
    if (p.value("omitOutput", false) && v.is_object() && v.size()==1 && v.value("omit",Json())==true) {
      slot.omitted_output = true;
      return nullptr;
    }
  }
  if (p.contains("constant") && p.at("constant") != v) invalid("Unsupported SDK mode");
  if (p.contains("values") && std::find(p["values"].begin(), p["values"].end(), v) == p["values"].end())
    invalid("Unsupported SDK parameter value");
  if (p.contains("bounds")) {
    double x = finite(v);
    if (x < p["bounds"][0].get<double>() || x > p["bounds"][1].get<double>()) invalid("Value outside SDK parameter bounds");
  }
  if constexpr (std::is_same_v<T, INT_PTR>) {
    if (p["type"] == "INT_PTR") {
      if (v.is_object()) return reinterpret_cast<INT_PTR>(task.resolve(v, "MediaTrack*"));
      const int index = integer(v, -1, INT32_MAX);
      auto proj = static_cast<ReaProject*>(task.project);
      auto get = reinterpret_cast<decltype(sdk_GetTrack)>(task.host.native_function("GetTrack"));
      auto master = reinterpret_cast<decltype(sdk_GetMasterTrack)>(task.host.native_function("GetMasterTrack"));
      auto track = index < 0 ? master(proj) : get(proj,index);
      if (!track) invalid("Track index outside the current project");
      return reinterpret_cast<INT_PTR>(track);
    }
  }
  if constexpr (std::is_same_v<T, ReaProject*>) {
    if (task.api=="ValidatePtr2" && v.is_null()) return nullptr;
    if (v.is_null() && p.value("nullable",false)) return static_cast<ReaProject*>(task.project);
    if (task.api=="SelectProjectInstance" && v.is_object() && v.size()==1 && v.contains("projectIndex")) {
      auto enumerate=reinterpret_cast<decltype(sdk_EnumProjects)>(task.host.native_function("EnumProjects"));
      auto project=enumerate(integer(v["projectIndex"],0,INT32_MAX),nullptr,0);
      if (!project) invalid("Project tab is no longer open");
      return project;
    }
    if (v.is_object()) {
      auto project=static_cast<ReaProject*>(task.resolve(v,"ReaProject*"));
      if (project!=task.project && task.api!="SelectProjectInstance") {
        if (!p.value("inactiveProject",false)) invalid("Select the project before accessing its objects");
        if (!(task.access&native_host_files)) throw Error("PERMISSION_DENIED","Inactive project metadata requires host file access");
      }
      return project;
    }
    integer(v, 0, 0);
    return static_cast<ReaProject*>(task.project);
  } else if constexpr (std::is_same_v<T, bool>) {
    if (!v.is_boolean()) invalid("Expected a boolean");
    return v.get<bool>();
  } else if constexpr (std::is_same_v<T, int>) {
    const int value=integer(v, INT32_MIN, INT32_MAX);
    if (p.value("encoding","")=="midi-division" && value<=0) {
      const auto word=static_cast<uint16_t>(value);
      const int frame_code=256-(word>>8);
      if (value==0 || (word&255)==0 || (frame_code!=24 && frame_code!=25 && frame_code!=29 && frame_code!=30))
        invalid("Expected positive MIDI PPQ or a signed SMPTE division word");
    }
    return value;
  } else if constexpr (std::is_same_v<T, unsigned int>) return uint32(v);
  else if constexpr (std::is_same_v<T, INT64> || std::is_same_v<T, INT_PTR>) return static_cast<T>(wide_integer(v));
  else if constexpr (std::is_same_v<T, size_t>) return native_size(v);
  else if constexpr (std::is_same_v<T, char>) return static_cast<char>(integer(v,std::numeric_limits<char>::min(),127));
  else if constexpr (std::is_floating_point_v<T>) {
    if constexpr (std::is_same_v<T,double>) {
      if (v.is_string() && p.value("encoding","")=="coordinate-double") {
        const auto& text=v.get_ref<const std::string&>();
        if (text.size()>64) invalid("Coordinate text exceeds the decimal number limit");
        return finite(Json::parse(text,nullptr,false));
      }
    }
    const auto x = static_cast<T>(finite(v));
    if (!std::isfinite(x)) invalid("Value outside floating-point range");
    return x;
  } else if constexpr (std::is_same_v<T, const char*>) {
    if (p.value("encoding","")=="pcm-decoder-filename") {
      if (v.is_null()) return nullptr;
      if (args[0].is_object() && args[0].contains("nativeDecoder")) {
        if (!(task.access & native_host_files)) throw Error("PERMISSION_DENIED","Opening a native decoder path requires host file access");
        return string_arg(v).c_str();
      }
      slot.scoped=app_path(task.handles.app_root,string_arg(v));
      return slot.scoped.c_str();
    }
    if (p.value("encoding","")=="module-resource") {
      if (v.is_number_integer()) return reinterpret_cast<const char*>(static_cast<uintptr_t>(integer(v,1,65535)));
      const auto& name=string_arg(v);
      if (name.empty()) invalid("Invalid module resource name");
      return name.c_str();
    }
    if (p.value("encoding","") == "heap-query") {
      if (v==Json{{"owned",true}}) return "";
      const auto& state=string_arg(v);
      if (!state.empty() && (task.access & 1026)!=1026) throw Error("PERMISSION_DENIED","State replacement requires write and project I/O access");
      return state.c_str();
    }
    if (p.contains("capacity")) {
      if (task.api=="MIDI_SetAllEvts") {
        const int count=integer(args.at(i+1),0,v.is_object() ? INT32_MAX : native_buffer_capacity);
        const char* data;
        if (v.is_object()) {
          slot.managed_buffer=byte_buffer(task,v,count);
          data=slot.managed_buffer->data();
        } else {
          bytes(v,count,slot);
          data=slot.buffer.data();
        }
        validate_packed_midi(data,count);
        return data;
      }
      if (p.value("documentBuffer",false) && v.is_object()) {
        const int count=integer(args.at(i+1),0,INT32_MAX);
        slot.managed_buffer=byte_buffer(task,v,count);
        return slot.managed_buffer->data();
      }
      int n = integer(args.at(i+1), 0, 65536);
      if (p.value("codecTag",false) && v.is_object() && (v.contains("nativeEncoderConfig") || v.contains("nativeEncoderProfile"))) {
        const bool has_profile=v.contains("nativeEncoderProfile");
        if (has_profile && task.api!="PCM_Sink_CreateEx") invalid("Published encoder profiles require PCM_Sink_CreateEx");
        const auto owner=retain_published_native_object(task,v,has_profile ? REAWEB_NATIVE_ENCODER_PROFILE : REAWEB_NATIVE_ENCODER_CONFIG,
                                                        has_profile ? "nativeEncoderProfile" : "nativeEncoderConfig");
        if (has_profile) slot.encoder_profile=*static_cast<const ReaWeb_NativeEncoderProfile*>(owner.get());
        const auto& config=has_profile ? slot.encoder_profile->config : *static_cast<const ReaWeb_NativeEncoderConfig*>(owner.get());
        if (n!=config.size || n<4 || !config.data) invalid("Published encoder configuration size does not match cfg_sz");
        slot.managed_buffer=std::make_shared<std::vector<char>>(config.data,config.data+n);
        task.validate_encoder_config(*slot.managed_buffer,true);
        return slot.managed_buffer->data();
      }
      if (n==0 && v.is_null() && task.api.find("PCM_Sink_Create")==0) return nullptr;
      if (v.is_null() && n == 0 && p["name"].get<std::string>().find("Optional") != std::string::npos) return nullptr;
      const bool extension_query=task.api=="PCM_Sink_GetExtension";
      if (extension_query && n==0 && v.is_null()) return nullptr;
      bytes(v, n, slot);
      if (extension_query && n<4) return nullptr;
      if (p.value("codecTag",false) && !task.validate_encoder_config(slot.buffer,false,extension_query)) {
        slot.unknown_encoder=true;
        return nullptr;
      }
      return slot.buffer.data();
    }
    if (p.value("encoding", "") == "null") {
      if (!v.is_null()) invalid("Only null is supported for this SDK mode");
      return nullptr;
    }
    if (task.api=="SetProjExtState" && (task.access & native_shared_state) && v.is_null() && (p["name"]=="key" || p["name"]=="value")) return nullptr;
    if (v.is_null() && p.value("nullable",false)) return nullptr;
    if (p.value("scope","")=="docker") {
      slot.scoped=native_shared_identifier(task,v);
      return slot.scoped.c_str();
    }
    auto enc = p.value("encoding","");
    const Json* input=&v;
    if (task.api=="OpenMediaExplorer" && v.is_object()) {
      if (v.size()!=2 || !v.contains("file") || v.value("returnWindow",Json())!=true)
        invalid("Expected {file,returnWindow:true}");
      input=&v.at("file");
    }
    const auto& text = string_arg(*input);
    if (enc=="scoped-ext-key" && (task.access & native_shared_state)) return text.c_str();
    if (!(task.access & native_shared_state) && task.api.compare(0,6,"GetSet")==0 &&
        text.compare(0,6,"P_EXT:")==0 && (p["name"]=="parmname" || p["name"]=="parameterName")) {
      if (task.handles.state_namespace.empty()) throw Error("PERMISSION_DENIED","Missing entry namespace");
      slot.scoped="P_EXT:"+task.handles.state_namespace+"_"+text.substr(6);
      return slot.scoped.c_str();
    }
    if (enc=="numeric-property" && p.contains("handleProperties") && p["handleProperties"].contains(text))
      return text.c_str();
    if (enc=="numeric-property" && !(text.size()>2 && ((text[1]=='_' && std::strchr("IBCDF",text[0])) || text.compare(0,3,"IP_")==0)))
      invalid("Expected a numeric SDK property name");
    if (enc=="search-subdir" && !(task.access & native_host_files))
      throw Error("PERMISSION_DENIED","SDK search paths require host file access");
    if (enc=="optional-path" && (!(task.access & native_host_files) || !(task.access & 2)))
      throw Error("PERMISSION_DENIED","Setting a host path requires write and host file access");
    if ((task.access & native_host_files) && (enc=="app-path" || enc=="existing-app-file" ||
        enc=="wav-snapshot" || enc=="png-snapshot" || enc=="preset-name" || enc=="installed-fx"))
      return text.c_str();
    if (enc == "wav-snapshot" || enc == "png-snapshot") {
      slot.snapshot = media_snapshot(task,fs::u8path(app_path(task.handles.app_root,text)),enc == "png-snapshot");
      slot.scoped = slot.snapshot->file.u8string();
      return slot.scoped.c_str();
    }
    if (enc == "app-path" || enc == "existing-app-file") {
      slot.scoped = app_path(task.handles.app_root, text);
      if (enc == "existing-app-file" && !fs::is_regular_file(fs::u8path(slot.scoped))) invalid("Expected an existing app file");
      return slot.scoped.c_str();
    }
    if (p.value("encoding", "") == "preset-name" &&
        (text.empty() || text.find_first_of("/\\:") != text.npos || text.front() == '.' ||
         text.find(".vstpreset") != text.npos || text.find(".VSTPRESET") != text.npos))
      invalid("Expected an installed preset name");
    if (p.value("encoding", "") == "scoped-ext-key") {
      if (text.compare(0,6,"P_EXT:") || text.size() <= 6 || text.size()>96 ||
          text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-",6) != text.npos)
        invalid("Expected P_EXT: followed by an entry-local key");
      slot.scoped = "P_EXT:" + task.handles.state_namespace + "_" + text.substr(6);
      return slot.scoped.c_str();
    }
    if (p.value("encoding", "") == "installed-fx") {
      auto colon = text.find(':');
      std::string_view id(text);
      if (colon != text.npos) {
        auto type = text.substr(0,colon);
        if (type != "VST" && type != "VST2" && type != "VST3" && type != "JS" && type != "AU" &&
            type != "DX" && type != "CLAP") invalid("Unsupported FX identifier prefix");
        id.remove_prefix(colon+1);
      }
      auto first = id.find_first_not_of(' ');
      if (first == id.npos) invalid("Empty FX identifier");
      id.remove_prefix(first);
      if (id.front() == '/' || id.front() == '~' || id.find("..") != id.npos ||
          id.find_first_of(":\\\r\n") != id.npos) invalid("Expected an installed FX identifier");
    }
    if ((task.access & native_shared_state) && task.api.size()>=8 && task.api.compare(task.api.size()-8,8,"ExtState")==0) return text.c_str();
    if (p.contains("scope") || p.value("encoding", "") == "key") {
      if (text.empty() || text.size() > 96 || text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != text.npos)
        invalid("Expected a bounded SDK state identifier");
      if (p.contains("scope")) {
        if (task.handles.state_namespace.empty()) throw Error("PERMISSION_DENIED", "Missing entry namespace");
        slot.scoped = task.handles.state_namespace + "_" + text;
        return slot.scoped.c_str();
      }
    }
    return text.c_str();
  } else if constexpr (std::is_same_v<T, HWND>) {
    if (v=="self" && p.value("documentWindow",false)) {
      const auto window=task.own_window ? task.own_window() : nullptr;
      if (!window) throw Error("WINDOW_UNAVAILABLE","No document-owned standalone window");
      return static_cast<HWND>(window);
    }
    if (v.is_null() && p.value("nullable",false)) return nullptr;
    auto window = static_cast<HWND>(task.resolve(v, "HWND"));
    const auto& role = task.handles.objects.at(v.at("handle").get_ref<const std::string&>()).identity;
    if (p["windowRole"] != "any" && p["windowRole"] != role) throw Error("INVALID_HANDLE", "Unexpected SDK window role");
    return window;
  } else if constexpr (std::is_same_v<T, IReaperControlSurface*>) {
    if (v.is_null()) return nullptr;
    if (v.is_object() && v.contains("nativeSurface"))
      return static_cast<IReaperControlSurface*>(published_native_object(task,v,REAWEB_NATIVE_CONTROL_SURFACE,"nativeSurface"));
    if (!v.is_object() || v.size()!=1 || !v.contains("handle") || !v.at("handle").is_string())
      invalid("Expected null or a control-surface registration handle");
    const auto found=task.handles.registrations.find(v.at("handle").get_ref<const std::string&>());
    if (found==task.handles.registrations.end() || found->second->type!="control-surface" || !found->second->address)
      throw Error("INVALID_HANDLE","Expected a live document-owned control surface");
    slot.registration=found->second;
    return static_cast<IReaperControlSurface*>(slot.registration->address);
  } else if constexpr (std::is_same_v<T, RECT*> || std::is_same_v<T, const RECT*>) {
    if (p["direction"] == "out") { if (!v.is_null()) invalid("Expected null for output rectangle"); return &slot.rect; }
    if (v.is_null() && p.value("nullable",false)) return nullptr;
    if (!v.is_array() || v.size() != 4) invalid("Expected four rectangle coordinates");
    const bool full=p.value("fullWindowsCoordinates",false);
    const int minimum=full ? INT32_MIN : -65536, maximum=full ? INT32_MAX : 65536;
    slot.rect = {integer(v[0],minimum,maximum), integer(v[1],minimum,maximum),
                 integer(v[2],minimum,maximum), integer(v[3],minimum,maximum)};
    if (full && task.api=="EnsureNotCompletelyOffscreen") {
      const auto& r=slot.rect;
      const auto [low,high]=std::minmax({r.left,r.top,r.right,r.bottom});
      if (low< -65536 || high>65536) {
        const int64_t width=int64_t(r.right)-r.left, height=int64_t(r.bottom)-r.top;
        if (width<0 || height<0 || width>INT32_MAX || height>INT32_MAX)
          invalid("Saved window extents must fit in nonnegative SDK integers");
      }
    }
    return &slot.rect;
  } else if constexpr (std::is_same_v<T, char*>) {
    if (p.value("encoding","")=="sdk-string") {
      if (args.back()==true && !v.is_string()) invalid("Expected SDK text for write mode");
      if (!v.is_null() && !v.is_string()) invalid("Expected null or initial SDK text");
      slot.buffer.resize(v.is_string() ? std::max<size_t>(65536,string_arg(v).size()+1) : 65536);
      if (!v.is_null()) {
        const auto& initial=string_arg(v);
        std::copy(initial.begin(),initial.end(),slot.buffer.begin());
      }
      register_text_buffer(task,slot);
      return slot.registered_text;
    }
    if (p.value("nullable",false) && v.is_null()) {
      const auto& capacity=args.at(i+1);
      if (capacity==0 || (p.value("nullableCapacity",false) && capacity.is_null())) return nullptr;
    }
    if (p.value("encoding", "") == "input-text") {
      slot.scoped = string_arg(v);
      return slot.scoped.data();
    }
    if (p.value("documentBuffer",false) && v.is_object()) {
      const int capacity=integer(args.at(i+1),1,INT32_MAX);
      slot.output_owner=byte_buffer(task,v,capacity);
      slot.buffer.resize(capacity);
      return slot.buffer.data();
    }
    const bool notes_input=task.api=="GetSetProjectNotes" && args[1]==true;
    if (v.is_object() && v.size()==1 && v.contains("handle") && v["handle"].is_string() && p.value("encoding","")!="bytes") {
      auto found=task.handles.registrations.find(v["handle"].get<std::string>());
      if (found==task.handles.registrations.end() || !found->second->buffer) throw Error("INVALID_HANDLE","Expected an owned output buffer");
      slot.output_owner=found->second->buffer;
      if (p.value("documentText",false)) {
        const auto capacity=notes_input ? slot.output_owner->size() :
          static_cast<size_t>(integer(args.at(i+1),1,INT32_MAX));
        if (capacity>slot.output_owner->size()) invalid("Document buffer is smaller than the requested text capacity");
        slot.buffer.assign(slot.output_owner->begin(),slot.output_owner->begin()+capacity);
      } else {
        output_buffer(nullptr,p,args,i,slot);
        if (slot.output_owner->size()!=slot.buffer.size()) invalid("Output capacity must match registered buffer");
        if (p["direction"]=="inout") slot.buffer=*slot.output_owner;
      }
      if (p["direction"]=="inout") {
        if (std::find(slot.buffer.begin(),slot.buffer.end(),char(0))==slot.buffer.end()) invalid("Text input requires a terminating NUL");
      }
    } else if (notes_input) {
      if (!v.is_null()) {
        const auto& text=string_arg(v);
        slot.buffer.assign(text.begin(),text.end());
      }
      slot.buffer.push_back('\0');
    } else output_buffer(v, p, args, i, slot);
    if (p.value("encoding","")=="state-chunk" && slot.buffer.front()!='\0' && (task.access & 1026)!=1026)
      throw Error("PERMISSION_DENIED","State replacement requires write and project I/O access");
    return slot.buffer.data();
  } else if constexpr (std::is_same_v<T, const char**> || std::is_same_v<T, MediaItem_Take**>) {
    if (!v.is_null()) invalid("Output parameters require a null placeholder");
    if constexpr (std::is_same_v<T, const char**>) return &slot.text;
    else return &slot.take;
  } else if constexpr (std::is_same_v<T, const GUID*> || std::is_same_v<T, GUID*>) {
    if (p["direction"] == "in") {
      auto& s = string_arg(v);
      if (!guid_text(s)) invalid("Expected a brace-delimited GUID");
      auto f = reinterpret_cast<decltype(sdk_stringToGuid)>(task.host.native_function("stringToGuid"));
      f(s.c_str(), &slot.guid);
    } else if (!v.is_null()) invalid("Output parameters require a null placeholder");
    return &slot.guid;
  } else if constexpr (std::is_same_v<T,MSG*>) {
    if (!v.is_object() || !v.contains("key") || !v.contains("down") || !v.at("down").is_boolean()) invalid("Expected {key,down}");
    const auto flag=[&](const char* field,bool fallback) {
      const auto it=v.find(field);
      if (it==v.end()) return fallback;
      if (!it->is_boolean()) invalid("Expected a keyboard message flag");
      return it->get<bool>();
    };
    const bool down=v.at("down")==true, system=flag("system",false);
    slot.message.hwnd=args[0].is_null()?nullptr:static_cast<HWND>(task.resolve(args[0],"HWND"));
    slot.message.message=system ? (down ? WM_SYSKEYDOWN : WM_SYSKEYUP) : (down ? WM_KEYDOWN : WM_KEYUP);
    slot.message.wParam=integer(v.at("key"),1,255);
    uint32_t keydata=integer(v.value("repeat",Json(1)),1,65535);
    keydata|=static_cast<uint32_t>(integer(v.value("scanCode",Json(0)),0,255))<<16;
    if (flag("extended",false)) keydata|=1u<<24;
    if (flag("altContext",system)) keydata|=1u<<29;
    if (flag("previous",!down)) keydata|=1u<<30;
    if (!down) keydata|=1u<<31;
    slot.message.lParam=static_cast<LPARAM>(keydata);
    slot.message.time=uint32(v.value("time",Json(0)));
    if (auto point=v.find("point"); point!=v.end()) {
      if (!point->is_array() || point->size()!=2) invalid("Expected screen point [x,y]");
      slot.message.pt.x=integer(point->at(0),INT32_MIN,INT32_MAX);
      slot.message.pt.y=integer(point->at(1),INT32_MIN,INT32_MAX);
    }
    return &slot.message;
  } else if constexpr (std::is_same_v<T,ISimpleMediaDecoder*>) {
    if (v.is_object() && v.contains("nativeDecoder")) {
      if (!args[1].is_null()) {
        if (!(task.access & native_host_files)) throw Error("PERMISSION_DENIED","Opening a native decoder path requires host file access");
        string_arg(args[1]);
      }
      const auto factory=static_cast<ReaWeb_NativeDecoderFactory*>(published_native_object(task,v,REAWEB_NATIVE_DECODER_FACTORY,"nativeDecoder"));
      task.check();
      slot.decoder.reset(static_cast<ISimpleMediaDecoder*>(factory->create(factory->user)));
      if (!slot.decoder) throw Error("NATIVE_UNAVAILABLE","Published decoder factory returned no decoder");
    } else if (args[1].is_null()) {
      audio_block(v,slot,false,&task);
      slot.decoder=std::make_unique<MemoryDecoder>(slot);
      slot.immutable_decoder=true;
    } else {
      if (!v.is_null()) invalid("Use null for the snapshot decoder descriptor");
      slot.decoder=std::make_unique<MemoryDecoder>(app_path(task.handles.app_root,string_arg(args[1])));
      slot.immutable_decoder=true;
    }
    return slot.decoder.get();
  } else if constexpr (std::is_same_v<T,WDL_VirtualWnd_BGCfg*>) {
    if (v.is_null()) return nullptr;
    auto& bg=slot.background;
    const bool descriptor=v.is_object() && v.contains("bitmap");
    if (descriptor && v.at("bitmap").is_null()) return &bg;
    bg.bgimage=static_cast<LICE_IBitmap*>(task.resolve(descriptor ? v.at("bitmap") : v,"LICE_IBitmap*"));
    if (descriptor) {
      const auto get_width=reinterpret_cast<decltype(sdk_LICE__GetWidth)>(task.host.native_function("LICE__GetWidth"));
      const auto get_height=reinterpret_cast<decltype(sdk_LICE__GetHeight)>(task.host.native_function("LICE__GetHeight"));
      const int width=get_width(bg.bgimage), height=get_height(bg.bgimage);
      if (auto it=v.find("margins"); it!=v.end()) {
        if (!it->is_array() || it->size()!=4) invalid("Expected background [left,top,right,bottom] margins");
        bg.bgimage_lt[0]=integer(it->at(0),INT32_MIN,INT32_MAX);
        bg.bgimage_lt[1]=integer(it->at(1),INT32_MIN,INT32_MAX);
        bg.bgimage_rb[0]=integer(it->at(2),INT32_MIN,INT32_MAX);
        bg.bgimage_rb[1]=integer(it->at(3),INT32_MIN,INT32_MAX);
        const bool sliced=bg.bgimage_lt[0]>0 && bg.bgimage_lt[1]>0 && bg.bgimage_rb[0]>0 && bg.bgimage_rb[1]>0;
        const auto outside=v.value("outside",Json::array({1,1,1,1}));
        if (!outside.is_array() || outside.size()!=4) invalid("Expected background [left,top,right,bottom] outside margins");
        if (sliced) {
          if (int64_t(bg.bgimage_lt[0])+bg.bgimage_rb[0]>width ||
              int64_t(bg.bgimage_lt[1])+bg.bgimage_rb[1]>height)
            invalid("Background margins overlap");
          bg.bgimage_lt_out[0]=integer(outside[0],1,width);
          bg.bgimage_lt_out[1]=integer(outside[1],1,height);
          bg.bgimage_rb_out[0]=integer(outside[2],1,width);
          bg.bgimage_rb_out[1]=integer(outside[3],1,height);
          const auto validate_outside=[](int extent,int a,int b,int oa,int ob) {
            if ((oa>a || ob>b) && int64_t(a)+b+oa+ob-2>extent)
              invalid("Background margins and outside bands exceed the source");
          };
          validate_outside(width,bg.bgimage_lt[0],bg.bgimage_rb[0],bg.bgimage_lt_out[0],bg.bgimage_rb_out[0]);
          validate_outside(height,bg.bgimage_lt[1],bg.bgimage_rb[1],bg.bgimage_lt_out[1],bg.bgimage_rb_out[1]);
        } else {
          for (const auto& margin:outside) integer(margin,INT32_MIN,INT32_MAX);
          bg.bgimage_lt[0]=0;
        }
      } else if (v.contains("outside")) invalid("Outside margins require background margins");
      const auto flags=uint32(v.value("alphaFlags",Json(0)));
      bg.bgimage_noalphaflags=static_cast<int32_t>(flags);
    }
    return &bg;
  } else if constexpr (std::is_same_v<T, MIDI_event_t*>) {
    return midi_event(v,slot);
  } else if constexpr (std::is_same_v<T, PCM_source**>) {
    if (!v.is_null()) invalid("Expected null for borrowed edit source");
    return &slot.editing;
  } else if constexpr (std::is_same_v<T, void*>) {
    if (task.api=="ShowPopupMenu" && p["name"]=="ctxOptional") {
      if (v.is_null()) return nullptr;
      const auto& menu=string_arg(args[0]);
      if (menu.compare(0,6,"track_")==0) return task.resolve(v,"MediaTrack*");
      if (menu.compare(0,4,"item")==0) return task.resolve(v,"MediaItem*");
      invalid("This SDK menu has no track or item context");
    }
    if (p.value("encoding","")=="property-value") {
      const auto& key=string_arg(args[i-1]);
      const auto& fields=p.at("properties");
      constexpr std::string_view lane_prefix="C_LANEPLAYS:";
      if (fields.contains(key)) slot.property_type=fields.at(key).get<std::string>();
      else if (key.compare(0,6,"P_EXT:")==0 && fields.contains("P_EXT:xyz")) slot.property_type="text";
      else if (key.compare(0,11,"P_LANENAME:")==0 && fields.contains("P_LANENAME:n")) slot.property_type="text";
      else if (key.compare(0,lane_prefix.size(),lane_prefix)==0 && fields.contains("C_LANEPLAYS:N")) {
        const auto end=key.data()+key.size();
        int lane=-1;
        const auto parse=std::from_chars(key.data()+lane_prefix.size(),end,lane);
        if (parse.ec!=std::errc{} || parse.ptr!=end || lane<0) invalid("Expected a nonnegative SDK lane index");
        slot.property_type=fields.at("C_LANEPLAYS:N").get<std::string>();
      }
      else if (key.compare(0,10,"P_UI_RECT:")==0 && fields.contains("P_UI_RECT:tcp.mute")) slot.property_type="text";
      else if (key.compare(0,6,"P_ENV:")==0 && fields.contains("P_ENV")) slot.property_type="TrackEnvelope";
      else invalid("No SDK type declaration for this property");
      if (v.is_null()) return nullptr;
      if (!(task.access & 2)) throw Error("PERMISSION_DENIED","Updating a property requires write access");
      const auto& type=slot.property_type;
      if (type=="text") { slot.scoped=string_arg(v); return slot.scoped.data(); }
      if (type=="double") { slot.real=finite(v); return &slot.real; }
      if (type=="float") {
        slot.single=static_cast<float>(finite(v));
        if (!std::isfinite(slot.single)) invalid("Value outside SDK float range");
        return &slot.single;
      }
      if (type=="int") { slot.number=integer(v,INT32_MIN,INT32_MAX); return &slot.number; }
      if (type=="char") { slot.byte_value=static_cast<signed char>(integer(v,-128,127)); return &slot.byte_value; }
      if (type=="bool") {
        if (!v.is_boolean()) invalid("Expected a boolean property");
        slot.flag=v.get<bool>(); return &slot.flag;
      }
      if (type=="GUID" && guid_text(string_arg(v))) {
        auto parse=reinterpret_cast<decltype(sdk_stringToGuid)>(task.host.native_function("stringToGuid"));
        parse(v.get_ref<const std::string&>().c_str(),&slot.guid);
        return &slot.guid;
      }
      invalid("This SDK property does not accept a scalar assignment");
    }
    if (p.value("encoding","") == "null") {
      if (!v.is_null()) invalid("This property is read-only");
      return nullptr;
    }
    if (p.contains("typeArg")) {
      if (v.is_null()) return nullptr;
      if (!v.is_object() || v.size()!=1 || !v.contains("handle") || !v["handle"].is_string())
        throw Error("INVALID_HANDLE","Expected a document handle or null");
      const auto& type=string_arg(args.at(p["typeArg"].get<int>()));
      try {
        return task.resolve(v,type);
      } catch (const Error& error) {
        if (error.code!="INVALID_HANDLE") throw;
        return nullptr;
      }
    }
    if (v.is_object() && v.contains("handle") && v["handle"].is_string()) {
      auto it = task.handles.objects.find(v["handle"].get<std::string>());
      if (it != task.handles.objects.end()) for (auto& type : p.at("allowedTypes"))
        if (type == it->second.type) return task.resolve(v,it->second.type);
    }
    throw Error("INVALID_HANDLE","Expected a document-owned track, item or envelope");
  } else if constexpr (std::is_same_v<T, PCM_source_transfer_t*>) {
    audio_block(v,slot,task.api == "CalculatePeaksFloatSrcPtr",&task); return &slot.audio;
  } else if constexpr (std::is_same_v<T, PCM_source_peaktransfer_t*>) {
    peak_block(task,v,slot); return &slot.peaks;
  } else if constexpr (std::is_same_v<T, unsigned char*>) {
    const int w=integer(args.at(i+1),1,native_bitmap_extent), h=integer(args.at(i+2),1,native_bitmap_extent);
    if (v.is_object()) {
      slot.managed_buffer=byte_buffer(task,v,static_cast<size_t>(w)*h);
      return reinterpret_cast<unsigned char*>(slot.managed_buffer->data());
    }
    bytes(v, w*h, slot);
    return reinterpret_cast<unsigned char*>(slot.buffer.data());
  } else if constexpr (std::is_pointer_v<T> && std::is_arithmetic_v<std::remove_pointer_t<T>>) {
    using Base = std::remove_cv_t<std::remove_pointer_t<T>>;
    if constexpr (std::is_same_v<T,int*>) {
      if (p.value("encoding","")=="midi-delay") {
        if (v.is_null()) return nullptr;
        slot.number=integer(v,INT32_MIN,INT32_MAX);
        return &slot.number;
      }
    }
    if constexpr (std::is_same_v<Base, double>) {
      if (p.contains("encoding")) {
        const bool managed=v.is_object();
        if (!v.is_null() && !managed) invalid("Expected null or a document-owned sample buffer");
        const int sample_limit=managed ? INT32_MAX : 8192;
        bool peaks = task.api != "GetAudioAccessorSamples";
        int channels = integer(args.at(peaks ? 3 : 2), 1, 64);
        int frames = integer(args.at(4), 1, sample_limit);
        int blocks = peaks ? (integer(args.at(5), 0, 115) == 0 ? 2 : 3) : 1;
        if (peaks && args.at(5) != 0 && args.at(5) != 115) invalid("Unknown peak format");
        if (peaks) { double rate = finite(args.at(1)); if (rate <= 0 || rate > 768000) invalid("Invalid peak rate"); }
        else integer(args.at(1), 1, 768000);
        if (managed) {
          slot.managed_buffer=byte_buffer(task,v);
          if (static_cast<size_t>(frames)>slot.managed_buffer->size()/sizeof(double)/channels/blocks)
            invalid("Document buffer is smaller than the requested sample extent");
        } else if (frames>sample_limit/channels/blocks) invalid("Sample buffer exceeds the allowed number of values");
        const size_t sample_count=static_cast<size_t>(channels)*frames*blocks;
        slot.samples.resize(sample_count);
        return slot.samples.data();
      }
    }
    if constexpr (std::is_same_v<Base, int>) {
      if (p.contains("count")) {
        constexpr auto max_vertices=native_document_buffer_budget/(2*sizeof(int));
        int n = integer(args.at(p["count"].get<int>()), INT32_MIN, static_cast<int>(max_vertices));
        if (n<3) return nullptr;
        if (v.is_object() && v.contains("buffer") && (v.size()==1 || (v.size()==2 && v.contains("offset")))) {
          const auto source=byte_buffer(task,v.at("buffer"));
          const auto offset=static_cast<size_t>(integer(v.value("offset",Json(0)),0,INT32_MAX));
          const auto bytes=static_cast<size_t>(n)*sizeof(int);
          if (offset%sizeof(int) || offset>source->size() || bytes>source->size()-offset)
            invalid("Polygon coordinate extent exceeds the document buffer");
          slot.coordinates.resize(n);
          if (bytes) std::memcpy(slot.coordinates.data(),source->data()+offset,bytes);
        } else {
          if (n>262144) invalid("Large polygons require document buffers");
          if (!v.is_array() || v.size() != static_cast<size_t>(n)) invalid("Coordinate count mismatch");
          for (const auto& x : v) slot.coordinates.push_back(integer(x,INT32_MIN,INT32_MAX));
        }
        return slot.coordinates.data();
      }
    }
    if constexpr (std::is_same_v<Base, double>) {
      if (v.is_null() && p.value("zeroOnNull",false)) return &slot.real;
    }
    bool input = p["direction"] != "out";
    if (p.value("encoding","")=="null") return nullptr;
    if (input && v.is_null() &&
        (p.value("nullable",false) || p["name"].get<std::string>().find("Optional") != std::string::npos)) return nullptr;
    if (!input && !v.is_null()) invalid("Output parameters require a null placeholder");
    if constexpr (std::is_same_v<Base, double>) { if (input) slot.real = finite(v); return &slot.real; }
    else if constexpr (std::is_same_v<Base, float>) {
      if (input) slot.single = static_cast<float>(finite(v));
      if (!std::isfinite(slot.single)) invalid("Value outside float range");
      return &slot.single;
    }
    else if constexpr (std::is_same_v<Base, int>) {
      if (!input && p.contains("secondOutput")) return slot.number_pair.data();
      if (input) {
        if (p.value("optionalWriteback",false) && v.is_object()) {
          if (v.size()!=1 || !v.contains("value")) invalid("Expected {value} for an SDK integer writeback");
          slot.number=integer(v.at("value"),INT32_MIN,INT32_MAX);
        } else if (p.contains("capacityFor")) {
          const auto& buffer=args.at(p.at("capacityFor").get<size_t>());
          const bool omitted=p.value("nullable",false) && buffer.is_null();
          int maximum=native_buffer_capacity;
          if ((p.value("documentBuffer",false) || p.value("textCapacity",false)) && buffer.is_object()) maximum=INT32_MAX;
          else if (p.value("textCapacity",false)) maximum=262144;
          slot.number=integer(v,omitted ? 0 : 1,maximum);
        } else slot.number=integer(v,INT32_MIN,INT32_MAX);
      }
      return &slot.number;
    } else if constexpr (std::is_same_v<Base, bool>) {
      if (input && !v.is_boolean()) invalid("Expected a boolean");
      if (input) slot.flag = v.get<bool>();
      return &slot.flag;
    } else if constexpr (std::is_same_v<Base, unsigned int>) { if (input) slot.bits = uint32(v); return &slot.bits; }
    else {
      static_assert(std::is_same_v<Base, INT64>);
      if (input) slot.wide = wide_integer(v);
      return &slot.wide;
    }
  } else {
    if (p.value("nullOnly",false)) {
      if (!v.is_null()) invalid("Pass null to create a document-owned resource");
      return nullptr;
    }
    if (v.is_null() && p.value("nullable",false)) return nullptr;
    if constexpr (std::is_same_v<T,PCM_source*>) {
      if (p.value("encoding","")=="peak-build-source" && v.is_object() && v.size()==1 && v.contains("copy"))
        return static_cast<T>(task.resolve(v.at("copy"),"PCM_source*"));
    }
    return static_cast<T>(task.resolve(v,p.at("type")));
  }
}

Json encode(double value) {
  if (!std::isfinite(value)) throw Error("NATIVE_RESULT", "Host returned a non-finite number");
  return value;
}

template<class T> T copy_config_scalar(const void* storage) {
  T value;
  std::memcpy(&value,storage,sizeof(value));
  return value;
}

int project_revision(NativeTask& task);

Json metronome_handle(NativeTask& task,const void* storage) {
  if (!storage) return nullptr;
  auto* source=copy_config_scalar<PCM_source*>(storage);
  if (!source) return nullptr;
  if (!task.host.native_function("GetProjectStateChangeCount"))
    throw Error("NATIVE_UNAVAILABLE","Host project revision is unavailable");
  const int revision=project_revision(task);
  const auto key=std::make_tuple(task.project,std::string("metronome-source"),std::string());
  if (const auto existing=task.handles.tokens.find(key); existing!=task.handles.tokens.end()) {
    const auto& object=task.handles.objects.at(existing->second);
    if (object.address==source && object.revision==revision) return {{"handle",existing->second}};
    task.handles.objects.erase(existing->second);
    task.handles.tokens.erase(existing);
  }
  if (task.handles.objects.size()>=4096) throw Error("HANDLE_LIMIT","Document handle table is full");
  const auto token=external_token();
  task.handles.objects[token]={source,"PCM_source*",token,"metronome",revision};
  task.handles.tokens[key]=token;
  return {{"handle",token}};
}

Json config_value(NativeTask& task,const Json& meta,const std::string& name,const void* storage,int size) {
  if (!storage) return nullptr;
  auto normalized=name;
  for (auto& c:normalized) if (c>='A' && c<='Z') c=static_cast<char>(c-'A'+'a');
  const auto& fields=meta.at("configFields");
  const auto layout=fields.find(normalized);
  if (layout==fields.end()) invalid("Configuration field has no verified storage layout");
  const auto& kind=layout->at(0).get_ref<const std::string&>();
  const int width=layout->at(1).get<int>();
  if (layout->at(2)==true) {
    const auto offset=reinterpret_cast<decltype(sdk_projectconfig_var_getoffs)>(task.host.native_function("projectconfig_var_getoffs"));
    const auto address=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(task.host.native_function("projectconfig_var_addr"));
    auto* active=task.host.current_project ? static_cast<ReaProject*>(task.host.current_project()) : nullptr;
    if (!offset || !address || !active) throw Error("NATIVE_UNAVAILABLE","Active project configuration is unavailable");
    if (kind=="metronome" && task.project!=active)
      throw Error("PROJECT_CHANGED","Metronome source belongs to the active project");
    int field_size=0;
    const int field=offset(name.c_str(),&field_size);
    const auto* project_storage=field>0 && field_size==size ? address(active,field) : nullptr;
    if (!project_storage)
      throw Error("NATIVE_RESULT","Host configuration does not match the active project field");
    if (project_storage!=storage) {
      if (size!=width)
        throw Error("NATIVE_RESULT","Host configuration does not match the active project field");
      const auto& named_fields=meta.at("configProjectOffsetFields");
      if (std::find(named_fields.begin(),named_fields.end(),normalized)==named_fields.end()) {
        const auto& master_fields=meta.at("configMasterFields");
        const auto attribute=master_fields.find(normalized);
        if (attribute==master_fields.end())
          throw Error("NATIVE_RESULT","Host configuration does not match the active project field");
        const auto master=reinterpret_cast<decltype(sdk_GetMasterTrack)>(task.host.native_function("GetMasterTrack"));
        const auto member=reinterpret_cast<decltype(sdk_GetSetMediaTrackInfo)>(task.host.native_function("GetSetMediaTrackInfo"));
        if (!master || !member) throw Error("NATIVE_UNAVAILABLE","Active master-track configuration is unavailable");
        auto* track=master(active);
        if (!track || member(track,attribute->get_ref<const std::string&>().c_str(),nullptr)!=project_storage)
          throw Error("NATIVE_RESULT","Host project field does not match the master-track attribute");
      }
      storage=project_storage;
    }
  }
#ifdef _WIN32
  if (size>0) {
    MEMORY_BASIC_INFORMATION region{};
    const auto start=reinterpret_cast<uintptr_t>(storage);
    if (!VirtualQuery(storage,&region,sizeof(region)) || region.State!=MEM_COMMIT ||
        (region.Protect&(PAGE_NOACCESS|PAGE_GUARD)) || (region.Protect&0xff)==PAGE_EXECUTE ||
        start-reinterpret_cast<uintptr_t>(region.BaseAddress)>region.RegionSize ||
        static_cast<size_t>(size)>region.RegionSize-(start-reinterpret_cast<uintptr_t>(region.BaseAddress)))
      throw Error("NATIVE_RESULT","Host configuration storage is not readable");
  }
#endif
  if (kind=="metronome" && size==sizeof(PCM_source*)) {
    return metronome_handle(task,storage);
  } else if (kind=="counter") {
    if (size==sizeof(int32_t)) return copy_config_scalar<int32_t>(storage);
    if (size==sizeof(int64_t)) return Json{{"int64",std::to_string(copy_config_scalar<int64_t>(storage))}};
  } else if (kind=="priority") {
    if (size==sizeof(uint8_t)) return copy_config_scalar<uint8_t>(storage);
    if (size==sizeof(int32_t)) return copy_config_scalar<int32_t>(storage);
  } else if (kind=="text-length" || kind=="text-variable" || kind=="text") {
    const bool valid=kind=="text-length" ? size>=0 && size<=262144 :
      kind=="text-variable" ? size>0 && size<=width : size==width;
    if (valid) {
      const auto* text=static_cast<const char*>(storage);
      const auto* end=std::find(text,text+size,char(0));
      if (kind!="text-length" && end==text+size)
        throw Error("NATIVE_RESULT","Host configuration text is not terminated");
      const std::string copy(text,end);
      return utf8(copy.c_str(),copy.size()+1);
    }
  } else if (size==width || (kind=="bytes-variable" && size>=0 && size<=width)) {
    if (kind=="i32") return copy_config_scalar<int32_t>(storage);
    if (kind=="u8") return copy_config_scalar<uint8_t>(storage);
    if (kind=="f32") return encode(copy_config_scalar<float>(storage));
    if (kind=="f64") return encode(copy_config_scalar<double>(storage));
    if (kind=="bytes" || kind=="bytes-variable") {
      if (!size) return Json::array();
      const auto* bytes=static_cast<const uint8_t*>(storage);
      return std::vector<uint8_t>(bytes,bytes+size);
    }
  }
  throw Error("NATIVE_RESULT","Unexpected host configuration field size");
}

Json peak_result(Slot& slot) {
  const auto& b=slot.peaks;
  if (b.peaks_out<0 || b.nchpeaks<1 || b.nchpeaks>slot.peak_channels ||
      static_cast<size_t>(b.peaks_out)*b.nchpeaks>slot.samples.size())
    throw Error("NATIVE_RESULT","Invalid SDK peak extent");
  Json max=Json::array(), min=Json::array();
  for (int i=0;i<b.peaks_out*b.nchpeaks;++i) {
    max.push_back(encode(slot.samples[i]));
    if (b.peaks_minvals_used && !slot.minimum.empty()) min.push_back(encode(slot.minimum[i]));
  }
  Json result={{"points",b.peaks_out},{"mode",b.output_mode},{"max",std::move(max)},{"min",std::move(min)}};
  const int points[]={b.extra_requested_data_out,b.extra_requested_data_out2};
  std::array<size_t,2> bytes{};
  Json extras=Json::array();
  for (size_t i=0;i<slot.peak_extra_count;++i) {
    const auto& extra=slot.peak_extras[i];
    if (!extra.buffer) {
      extras.push_back(nullptr);
      continue;
    }
    if (points[i]<0 || points[i]>b.numpeak_points)
      throw Error("NATIVE_RESULT","Invalid SDK peak extra extent");
    bytes[i]=static_cast<size_t>(points[i])*b.nchpeaks*extra.block_size;
    if (bytes[i]>extra.storage.size()*sizeof(uint32_t) || bytes[i]>extra.buffer->size())
      throw Error("NATIVE_RESULT","Invalid SDK peak extra size");
    Json field={{"buffer",extra.handle},{"points",points[i]},{"bytes",bytes[i]}};
    if (slot.legacy_spectral) result["spectral"]=std::move(field);
    else {
      field["type"]=std::string(1,static_cast<char>(extra.type));
      extras.push_back(std::move(field));
    }
  }
  if (!extras.empty()) result["extras"]=std::move(extras);
  for (size_t i=0;i<slot.peak_extra_count;++i) {
    const auto& extra=slot.peak_extras[i];
    if (bytes[i]) std::memcpy(extra.buffer->data(),extra.storage.data(),bytes[i]);
  }
  return result;
}

Json edit_source(NativeTask&, PCM_source*);
Json outputs(NativeTask& task, const Json& params, const Json& args, Slot* slots, Json result) {
  Json out = Json::object();
  for (size_t i = 0; i < params.size(); ++i) {
    const auto& p = params[i];
    if (p["direction"] == "in") continue;
    const auto& type = p.at("type");
    auto& slot = slots[i];
    if (p.value("encoding","")=="sdk-string" && args.back()==true) continue;
    if (p.value("optionalWriteback",false) && !args[i].is_object()) continue;
    auto& v = out[p.at("name").get_ref<const std::string&>()];
    if (slot.omitted_output) continue;
    if (p.value("encoding","")=="sdk-string") {
      if (result==true) v=utf8(slot.registered_text,std::min(std::max(0,slot.registered_size),262144));
      continue;
    }
    if (p.value("nullable",false) && type=="char*" && slot.buffer.empty()) continue;
    if (p.value("encoding","")=="string-list") {
      v=Json::array();
      size_t offset=0;
      while (offset<slot.buffer.size() && slot.buffer[offset]) {
        auto text=utf8(slot.buffer.data()+offset,slot.buffer.size()-offset);
        offset+=text.get_ref<const std::string&>().size()+1;
        v.push_back(std::move(text));
      }
      continue;
    }
    if (args[i].is_null() && p["direction"] == "inout" && type != "char*" && !p.value("zeroOnNull",false)) v = nullptr;
    else if (p.value("encoding","") == "peak-block") {
      v=peak_result(slot);
    } else if (!slot.samples.empty()) {
      if (slot.managed_buffer) {
        v=args[i];
        std::memcpy(slot.managed_buffer->data(),slot.samples.data(),slot.samples.size()*sizeof(double));
      } else {
        v = Json::array();
        for (auto x : slot.samples) v.push_back(encode(x));
      }
    } else if (type == "double*") v = encode(slot.real);
    else if (p.contains("secondOutput")) {
      v=slot.number_pair[0];
      out[p.at("secondOutput").get_ref<const std::string&>()]=slot.number_pair[1];
    } else if (type == "int*" || p.value("optionalWriteback",false)) v = slot.number;
    else if (type == "bool*") v = slot.flag;
    else if (type == "unsigned int*") v = slot.bits;
    else if (type == "INT64*") v = {{"int64", std::to_string(slot.wide)}};
    else if (type == "const char**") v = utf8(slot.text);
    else if (type == "RECT*") v = Json::array({slot.rect.left, slot.rect.top, slot.rect.right, slot.rect.bottom});
    else if (type == "GUID*") v = guid_value(task, &slot.guid);
    else if (type == "PCM_source**") v = edit_source(task,slot.editing);
    else if (type == "MediaItem_Take**") v = task.handle(slot.take, "MediaItem_Take*");
    else if (p.value("encoding", "") == "bytes") {
      const bool ok=result != false && result != 0;
      const int n=ok ? slots[i+1].number : 0;
      if (n < 0 || static_cast<size_t>(n) > slot.buffer.size()) throw Error("NATIVE_BUFFER_SIZE", "Host requires a larger byte buffer");
      if (slot.output_owner) {
        if (!ok) continue;
        v=args[i];
        std::copy_n(slot.buffer.begin(),n,slot.output_owner->begin());
      } else {
        v=Json::array();
        for (int j=0; j<n; ++j) v.push_back(static_cast<unsigned char>(slot.buffer[j]));
      }
    } else {
      if (slot.output_owner && p.value("documentText",false)) {
        const auto end=std::find(slot.buffer.begin(),slot.buffer.end(),char(0));
        const auto length=static_cast<size_t>(end-slot.buffer.begin());
        v=length>=262144 ? args[i] : utf8_output(slot.buffer);
        std::copy(slot.buffer.begin(),slot.buffer.end(),slot.output_owner->begin());
        continue;
      }
      v = p.value("encoding","")=="utf8" && p.contains("capacity")
        ? utf8_output(slot.buffer) : utf8(slot.buffer.data(),slot.buffer.size());
      if (slot.output_owner) *slot.output_owner=slot.buffer;
    }
  }
  return out.empty() ? result : Json{{"returnValue", std::move(result)}, {"out", std::move(out)}};
}
static_assert(REAPER_PITCHSHIFT_API_VER == 20);
using Release = std::function<void(void*)>;
struct SinkTrackHintDeclaration;
thread_local SinkTrackHintDeclaration* active_sink_factory=nullptr;
struct SinkTrackHintDeclaration {
  void* sink=nullptr;
  int contract=0;
};
struct SourceDeclaration {
  void* source=nullptr;
  bool conflict=false;
  int contract=0;
  int record(void* candidate,int value=1) {
    if (source && (source!=candidate || contract!=value)) conflict=true;
    if (conflict) return 0;
    source=candidate;
    contract=value;
    return 1;
  }
  bool matches(void* candidate) const { return source==candidate && !conflict; }
};
struct SourceFactoryDeclarations {
  SourceDeclaration item_context, slices, midi_preview;
};
thread_local SourceFactoryDeclarations* active_source_factory=nullptr;

constexpr int vorbis_channel_limit=255;

struct OwnedResource {
  Release destroy;
  std::shared_ptr<MediaSnapshot> snapshot;
  bool transferred = false;
  decltype(sdk_PCM_Source_BuildPeaks) peak_build = nullptr;
  bool peak_build_interaction = false;
  std::shared_ptr<void> parent;
  int* midi_stream_delay=nullptr;
  bool transferable=false;
  bool file_source=false;
  bool immutable_decoder=false;
  int bitmap_padding_revision=-1;
  int manual_peak_channels=0;
  std::vector<std::shared_ptr<void>> sink_arguments;
  std::shared_ptr<void> sink_final_metadata;
  bool sink_finished=false;
  int sink_track_hint=0;
  int sink_low_input_rate=0;
  bool sink_extended_vorbis=false;
  bool sink_mp3_downmix=false;
  bool source_item_context=false;
  bool source_owned_slices=false;
  bool source_slice_decoder=false;
  int source_midi_preview=0;
  std::shared_ptr<MIDI_eventlist> preview_events;
  uint64_t preview_generation=0;
  bool preview_scheduled=false;
  void poll_preview_completion(PCM_source& source) {
    if (source_midi_preview!=REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1 || !preview_events) return;
    uint64_t completed=0;
    if (source.Extended(REAWEB_SOURCE_EXT_AUDITION_COMPLETION,&completed,nullptr,nullptr)>0 &&
        completed==preview_generation) preview_events.reset();
  }
  void operator()(void* ptr) const {
    if (peak_build) peak_build(static_cast<PCM_source*>(ptr),2);
    if (!transferred) {
      if (source_midi_preview) static_cast<PCM_source*>(ptr)->Extended(PCM_SOURCE_EXT_SHOWMIDIPREVIEW,nullptr,nullptr,nullptr);
      destroy(ptr);
    }
  }
};
thread_local std::list<std::weak_ptr<void>> pending_preview_completion;
// A stop status does not acknowledge list release. Keep editor snapshots across page teardown.
struct EditorAuditions {
  std::vector<std::shared_ptr<MIDI_eventlist>> lists;
  size_t bytes=0;
};
thread_local std::map<HWND,EditorAuditions> editor_auditions;
template<class T> Release releaser(NativeTask& t, const Json& meta) {
  using Fn = void(*)(T);
  auto address = t.host.native_function(meta.at("release").get_ref<const std::string&>().c_str());
  return [f=reinterpret_cast<Fn>(address)](void* ptr){ f(static_cast<T>(ptr)); };
}
int project_revision(NativeTask& t) {
  auto f = reinterpret_cast<decltype(sdk_GetProjectStateChangeCount)>(t.host.native_function("GetProjectStateChangeCount"));
  return f(static_cast<ReaProject*>(t.project));
}
Json edit_source(NativeTask& t, PCM_source* raw) {
  if (!raw) return nullptr;
  auto valid = reinterpret_cast<decltype(sdk_ValidatePtr2)>(t.host.native_function("ValidatePtr2"));
  if (!valid(static_cast<ReaProject*>(t.project),raw,"PCM_source*")) throw Error("INVALID_HANDLE","Edit source outside current project");
  const int revision = project_revision(t);
  const auto key = std::make_tuple(static_cast<void*>(raw),std::string("edit-source"),std::string());
  if (auto it=t.handles.tokens.find(key); it!=t.handles.tokens.end()) {
    if (t.handles.objects.at(it->second).revision == revision) return {{"handle",it->second}};
    t.handles.objects.erase(it->second);
    t.handles.tokens.erase(it);
  }
  if (t.handles.objects.size()>=4096) throw Error("HANDLE_LIMIT","Document handle table is full");
  auto token=external_token();
  t.handles.objects[token]={raw,"PCM_source*",token,"edit-source",revision};
  t.handles.tokens[key]=token;
  return {{"handle",token}};
}
Json borrowed_object(NativeTask& t, void* raw, const Json& meta, const Json& args) {
  if (!raw) return nullptr;
  const auto type = meta.at("returnType").get<std::string>();
  std::string parent;
  int revision = 0;
  unsigned depth = 0;
  if (meta.contains("borrowedFrom")) {
    parent = args[0].at("handle").get<std::string>();
    depth = t.handles.objects.at(parent).depth + 1;
    if (depth > 8) throw Error("HANDLE_LIMIT", "Source parent chain exceeds eight levels");
    revision = project_revision(t);
  } else parent = std::to_string(args[0].get<int>());
  auto key = std::make_tuple(raw,type,type=="PCM_source*" ? parent : std::string());
  if (auto it=t.handles.tokens.find(key); it != t.handles.tokens.end()) {
    auto& obj = t.handles.objects.at(it->second);
    if (obj.parent == parent && obj.revision == revision) return {{"handle", it->second}};
    t.handles.objects.erase(it->second);
    t.handles.tokens.erase(it);
  }
  if (t.handles.objects.size() >= 4096) throw Error("HANDLE_LIMIT", "Document handle table is full");
  auto token = external_token();
  t.handles.objects[token] = {raw, type, token, parent, revision, depth};
  t.handles.tokens[key] = token;
  return {{"handle",token}};
}
static_assert(std::is_same_v<decltype(sdk_GetMainHwnd), decltype(sdk_MIDIEditor_GetActive)> &&
              std::is_same_v<decltype(sdk_GetMainHwnd), decltype(sdk_Splash_GetWnd)> &&
              std::is_same_v<decltype(sdk_GetMainHwnd), decltype(sdk_GetTooltipWindow)>);
std::pair<HWND,std::string> fx_window(NativeTask& t, const std::string& role, const Json& parent, int fx) {
  HWND window;
  GUID* guid;
  if (role == "TrackFX_GetFloatingWindow") {
    auto track = static_cast<MediaTrack*>(t.resolve(parent,"MediaTrack*"));
    auto get = reinterpret_cast<decltype(sdk_TrackFX_GetFloatingWindow)>(t.host.native_function("TrackFX_GetFloatingWindow"));
    auto id = reinterpret_cast<decltype(sdk_TrackFX_GetFXGUID)>(t.host.native_function("TrackFX_GetFXGUID"));
    window = get(track,fx); guid = id(track,fx);
  } else {
    auto take = static_cast<MediaItem_Take*>(t.resolve(parent,"MediaItem_Take*"));
    auto get = reinterpret_cast<decltype(sdk_TakeFX_GetFloatingWindow)>(t.host.native_function("TakeFX_GetFloatingWindow"));
    auto id = reinterpret_cast<decltype(sdk_TakeFX_GetFXGUID)>(t.host.native_function("TakeFX_GetFXGUID"));
    window = get(take,fx); guid = id(take,fx);
  }
  return {window,guid ? guid_value(t,guid).get<std::string>() : ""};
}
Json window_object(NativeTask& t, HWND window, const std::string& role, const Json& args) {
  if (!window) return nullptr;
  std::string parent;
  int index = 0;
  std::string guid;
  if (role == "TrackFX_GetFloatingWindow" || role == "TakeFX_GetFloatingWindow") {
    index = args[1].get<int>();
    auto current = fx_window(t,role,args[0],index);
    if (current.first != window || current.second.empty()) throw Error("INVALID_HANDLE","Floating FX window changed");
    guid = std::move(current.second);
    parent = args[0]["handle"].get<std::string>();
  } else if (role == "MIDIEditor_GetActive") {
    auto get = reinterpret_cast<decltype(sdk_MIDIEditor_GetTake)>(t.host.native_function("MIDIEditor_GetTake"));
    auto take = t.handle(get(window), "MediaItem_Take*");
    if (take.is_null()) throw Error("INVALID_HANDLE", "Active editor has no current-project take");
    parent = take["handle"].get<std::string>();
  }
  auto key = std::make_tuple(static_cast<void*>(window),role,std::string());
  if (auto it = t.handles.tokens.find(key); it != t.handles.tokens.end()) {
    const auto& object = t.handles.objects.at(it->second);
    if (object.parent == parent && object.fx_guid == guid && object.fx_index == index &&
        (!object.window_alive || object.window_alive())) return {{"handle",it->second}};
    t.handles.objects.erase(it->second);
    t.handles.tokens.erase(it);
  }
  if (t.handles.objects.size() >= 4096) throw Error("HANDLE_LIMIT", "Document handle table is full");
  auto token = external_token();
  NativeHandles::Object object{window, "HWND", role, parent, 0, 0, index, std::move(guid)};
  if (role=="OpenMediaExplorer") {
    struct WindowIdentity {
      HWND window;
#ifdef _WIN32
      std::basic_string<TCHAR> property;
#else
      std::string property;
#endif
      bool alive() const { return IsWindow(window) && GetProp(window,property.c_str())==this; }
      ~WindowIdentity() { if (alive()) RemoveProp(window,property.c_str()); }
    };
    if (!IsWindow(window)) throw Error("INVALID_HANDLE","Media Explorer window has closed");
#ifdef _WIN32
    DWORD process=0;
    if (!GetWindowThreadProcessId(window,&process) || process!=GetCurrentProcessId())
      throw Error("INVALID_HANDLE","Expected a host Media Explorer window");
#endif
    auto identity=std::make_shared<WindowIdentity>();
    identity->window=window;
    const auto property="ReaWebAPI.Borrowed."+token;
    identity->property.assign(property.begin(),property.end());
    if (!SetProp(window,identity->property.c_str(),identity.get()) || !identity->alive())
      throw Error("INVALID_HANDLE","Could not bind the Media Explorer window");
    object.window_alive=[identity]{return identity->alive();};
  }
  t.handles.objects[token] = std::move(object);
  t.handles.tokens[key] = token;
  return {{"handle",token}};
}
template<class Font>
Json theme_font_fields(const Font& font, Json face) {
  return {{"face",std::move(face)},{"height",font.lfHeight},{"width",font.lfWidth},
    {"escapement",font.lfEscapement},{"orientation",font.lfOrientation},{"weight",font.lfWeight},
    {"italic",uint8_t(font.lfItalic)},{"underline",uint8_t(font.lfUnderline)},{"strikeOut",uint8_t(font.lfStrikeOut)},
    {"charSet",uint8_t(font.lfCharSet)},{"outPrecision",uint8_t(font.lfOutPrecision)},{"clipPrecision",uint8_t(font.lfClipPrecision)},
    {"quality",uint8_t(font.lfQuality)},{"pitchAndFamily",uint8_t(font.lfPitchAndFamily)}};
}
#ifdef _WIN32
Json theme_font(INT_PTR value, int fallback) {
  if (value==fallback) return fallback;
  LOGFONTA font{};
  if (!copy_host_memory(reinterpret_cast<const void*>(value),&font,sizeof(font)))
    throw Error("NATIVE_RESULT","Host did not supply a readable LOGFONT");
  const auto length=static_cast<int>(std::find(std::begin(font.lfFaceName),std::end(font.lfFaceName),'\0')-font.lfFaceName);
  std::string face;
  if (length) {
    wchar_t wide[LF_FACESIZE]{};
    const int count=MultiByteToWideChar(CP_ACP,0,font.lfFaceName,length,wide,LF_FACESIZE);
    char utf8[LF_FACESIZE*4]{};
    const int bytes=count ? WideCharToMultiByte(CP_UTF8,0,wide,count,utf8,sizeof(utf8),nullptr,nullptr) : 0;
    if (!bytes) throw Error("NATIVE_RESULT","Host font face name is invalid");
    face.assign(utf8,bytes);
  }
  return theme_font_fields(font,std::move(face));
}
#else
Json theme_font(NativeTask& task, int index, INT_PTR value, int fallback) {
  if (value==fallback) return fallback;
  const auto load=reinterpret_cast<decltype(sdk_GetColorThemeStruct)>(task.host.native_function("GetColorThemeStruct"));
  int bytes=0;
  const auto* base=load ? static_cast<const char*>(load(&bytes)) : nullptr;
  const size_t offset=index==-1 ? 0 : sizeof(LOGFONT);
  if (!base || (index!=-1 && index!=-2) || bytes<int(offset+sizeof(LOGFONT)) ||
      value!=reinterpret_cast<INT_PTR>(base+offset))
    throw Error("NATIVE_UNAVAILABLE","Host did not confirm the SWELL theme font layout");
  return native_theme_font(base+offset);
}
#endif
template<class R, class... A, size_t... I>
Json typed(NativeTask& task, const Json& args, const Json& meta, R(*address)(A...), std::index_sequence<I...>) {
  std::array<Slot, sizeof...(A)> slots;
  const auto& params = meta.at("parameters");
  std::tuple<A...> native{decode<A>(task, args, params[I], I, slots[I])...};
  task.check();
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_PCM_Sink_GetExtension)>) {
    if (task.api=="PCM_Sink_GetExtension") {
      if (slots[0].unknown_encoder) {
        ++task.calls;
        return "";
      }
      if (!std::get<0>(native)) std::get<1>(native)=0;
    }
  }
  int sink_low_input_rate=0;
  bool sink_extended_vorbis=false;
  bool sink_mp3_downmix=false;
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_PCM_Sink_CreateEx)>) {
    if (task.api=="PCM_Sink_CreateEx") {
      const auto& [project,file,config,config_size,channels,rate,peaks]=native;
      const auto& profile=slots[2].encoder_profile;
      if (profile && (channels!=profile->channels || rate!=profile->sample_rate || int(peaks)!=profile->build_peaks))
        invalid("Encoder settings do not match the published profile");
      const bool extended_rate=rate<1000 || rate>1536000;
      if (extended_rate || channels>128) {
        const auto has_format=[&](const char* tag) { return config && config_size>=4 && !std::memcmp(config,tag,4); };
        const bool lossless=has_format("evaw") || has_format("ffia") || has_format("ffac") || has_format("kpvw");
        const bool dialog_config=config_size>4 && !slots[2].managed_buffer;
        const bool flac=channels<=8 && has_format("calf") && (rate<1000 || config_size==4 || dialog_config);
        const bool vorbis=has_format("vggo") && channels<=vorbis_channel_limit;
        const auto extension=reinterpret_cast<decltype(sdk_PCM_Sink_GetExtension)>(task.host.native_function("PCM_Sink_GetExtension"));
        bool resampling_encoder=false;
        if (config && (config_size==4 || dialog_config) && channels<=8 && rate>0 && extended_rate) {
          const char* selected=extension ? extension(config,config_size) : nullptr;
          sink_mp3_downmix=channels>2 && has_format("l3pm");
          resampling_encoder=sink_mp3_downmix || (channels<=2 && has_format("l3pm")) || (selected && std::string_view(selected)=="opus");
          if (resampling_encoder && rate<1000) sink_low_input_rate=rate;
        }
        if (vorbis) {
          if (rate<1000) sink_low_input_rate=rate;
          sink_extended_vorbis=true;
        }
        bool default_wave=false;
        if (!config && !config_size && file && extension) {
          const char* host_default=extension(nullptr,0);
          default_wave=host_default && std::string_view(host_default)=="wav";
        }
        if ((!lossless && !flac && !vorbis && !resampling_encoder && !profile && !default_wave) ||
            int64_t(channels)*rate*8>INT32_MAX)
          invalid("Extended encoder settings require a supported configuration and a bounded byte rate");
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_CreateMIDIInput)>) {
    if (task.api=="CreateMIDIInput") {
      const auto count=reinterpret_cast<decltype(sdk_GetNumMIDIInputs)>(task.host.native_function("GetNumMIDIInputs"));
      const int device=std::get<0>(native);
      if (device<0 || device>=count()) {
        ++task.calls;
        return nullptr;
      }
    }
  }
  uint64_t bitmap_reservation=0;
  NativeHandles::Object* resizing_bitmap=nullptr;
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_CreateBitmap)>) {
    if (task.api=="LICE_CreateBitmap") bitmap_reservation=check_bitmap_allocation(task,nullptr,std::get<1>(native),
                                                                                 std::get<2>(native),std::get<0>(native)!=0);
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE__resize)>) {
    if (task.api=="LICE__resize") {
      const auto& token=args[0].at("handle").get_ref<const std::string&>();
      const auto found=task.handles.objects.find(token);
      if (found==task.handles.objects.end() || !task.handles.resources.count(token))
        throw Error("INVALID_HANDLE","Only a document-owned bitmap can be resized");
      resizing_bitmap=&found->second;
      bitmap_reservation=check_bitmap_allocation(task,resizing_bitmap,std::get<1>(native),std::get<2>(native));
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_Clear)>) {
    if (task.api=="LICE_Clear") {
      const auto& [bitmap,color]=native;
      if (bitmap && bitmap->getWidth()>0 && bitmap->getHeight()>0 && bitmap->getRowSpan()>0) {
        const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
        const auto height=bitmap_physical_extent(bitmap->getHeight(),scale);
        const auto work=uint64_t(bitmap->getRowSpan())*std::max(0,height);
        if (work>4*1024*1024) {
          if (auto* bits=bitmap->getBits()) {
            const auto pixels=bitmap_pixels(task,bitmap,bits);
            const auto stored_pixels=uint64_t(pixels.stride)*pixels.height;
            if (stored_pixels>bitmap_pixel_budget(task)-task.bitmap_clear_host_pixels)
              invalid("Bitmap clears exceed the native task drawing-work budget");
            task.check();
            task.bitmap_clear_host_pixels+=stored_pixels;
            ++task.calls;
            task.interact([&]{address(bitmap,color);});
            return nullptr;
          }
        }
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_ScaledBlit)>) {
    if (task.api=="LICE_ScaledBlit") {
      auto& [dest,source,x,y,w,h,sx,sy,sw,sh,alpha,mode]=native;
      const int blend=mode&LICE_BLIT_MODE_MASK;
      if (!dest || !source || !w || !h || alpha==0) {
        ++task.calls;
        return nullptr;
      }
      const auto scale=dest->Extended(LICE_EXT_GET_SCALING,nullptr);
      const auto coordinate_scale=scale>0 && !(mode&LICE_BLIT_IGNORE_SCALING) ? scale : 256;
      const bool physical_coordinates=(mode&LICE_BLIT_IGNORE_SCALING) ||
        (scale<=0 && source->Extended(LICE_EXT_GET_SCALING,nullptr)<=0);
      const auto outside=[&](int start,int extent,int bitmap_extent) {
        const auto physical_start=int64_t(start)*coordinate_scale/256;
        const auto physical_end=physical_start+int64_t(extent)*coordinate_scale/256;
        const auto low=std::min(physical_start,physical_end),high=std::max(physical_start,physical_end);
        const auto physical_extent=bitmap_physical_extent(bitmap_extent,scale);
        if (physical_coordinates) {
          // The integer-copy path can use a wider source span when float conversion rounds up.
          if (high==0 && (extent<0 || double(static_cast<float>(extent))<=extent)) return true;
          if (low==physical_extent) return true;
        }
        return high<0 || low>physical_extent;
      };
      if (outside(x,w,dest->getWidth()) || outside(y,h,dest->getHeight())) {
        ++task.calls;
        return nullptr;
      }
      const bool channel_copy=blend>=LICE_BLIT_MODE_CHANCOPY;
      const bool source_alpha=(mode&LICE_BLIT_USE_ALPHA)!=0;
      if (!channel_copy && !safe_lice_blend_gain(blend,alpha,source_alpha) &&
          !safe_scaled_source_alpha_gain(task,dest,source,mode,alpha))
        invalid("Scaled blit gain exceeds WDL blend arithmetic");
      if (channel_copy) {
        const auto unscaled=[](LICE_IBitmap* bitmap){return bitmap->Extended(LICE_EXT_GET_SCALING,nullptr)<=0;};
        const auto pixel_aligned=[](float v){return std::abs(v-std::floor(v+0.5f))<0.03f;};
        const bool physical=(mode&LICE_BLIT_IGNORE_SCALING) || (unscaled(dest) && unscaled(source));
        const auto factor=source->Extended(LICE_EXT_GET_SCALING,nullptr);
        const auto dest_factor=dest->Extended(LICE_EXT_GET_SCALING,nullptr);
        if (factor>INT32_MAX || dest_factor>INT32_MAX) invalid("Invalid host bitmap scale");
        const bool scaled_flipped=factor>0 && source->isFlipped();
        const bool bilinear=(mode&LICE_BLIT_FILTER_MASK)==LICE_BLIT_FILTER_BILINEAR;
        const auto source_scale=(mode&LICE_BLIT_IGNORE_SCALING) || factor<=0 ? 256 : factor;
        const auto destination_scale=(mode&LICE_BLIT_IGNORE_SCALING) || dest_factor<=0 ? 256 : dest_factor;
        const auto source_pixel=[source_scale](float value) {
          return static_cast<float>(double(value)*source_scale/256);
        };
        const auto dest_pixel=[destination_scale](int value) {
          return static_cast<int>(std::clamp<int64_t>(int64_t(value)*destination_scale/256,INT32_MIN,INT32_MAX));
        };
        const float source_width=source_pixel(sw),source_height=source_pixel(sh);
        const int dest_width=dest_pixel(w),dest_height=dest_pixel(h);
        const bool integer_path=std::abs(source_width-dest_width)<0.001 && std::abs(source_height-dest_height)<0.001 &&
          (!bilinear || (pixel_aligned(source_pixel(sx)) && pixel_aligned(source_pixel(sy))));
        if (!integer_path) {
          // The resampler has no software channel-copy kernel. Delegate the valid call to the host, including accelerators.
          if (std::abs(alpha)>INT32_MAX/256 ||
              (source_width==1 && source_height==1 && (dest_width>2 || dest_height>2) && !source->getBits()))
            invalid("Channel resampling exceeds WDL arithmetic or source storage");
          check_scaled_blit(dest,source,x,y,w,h,sx,sy,sw,sh,mode,true);
          ++task.calls;
          std::apply(address,native);
          task.check();
          return nullptr;
        }
        const bool scaled_copy=factor>0 && factor==dest_factor &&
          !source->isFlipped() && w>0 && h>0 && sw==w && sh==h &&
          sx>=0 && sy>=0 && sx+sw<=source->getWidth() && sy+sh<=source->getHeight() &&
          std::floor(sx)==sx && std::floor(sy)==sy &&
          int64_t(w)*factor%256==0 && int64_t(h)*factor%256==0 &&
          int64_t(sx)*factor%256==0 && int64_t(sy)*factor%256==0;
        const bool same_extent=!scaled_flipped && (physical || scaled_copy) && w>0 && h>0 &&
          std::abs(sw-w)<0.001 && std::abs(sh-h)<0.001 &&
          (!bilinear || (pixel_aligned(sx) && pixel_aligned(sy)));
        const auto scaled_integer_copy=[&] {
          if (physical && !scaled_flipped) return false;
          const auto axis=[&](int origin,int length,float start,float span,int extent,int dest_extent,bool flipped) {
            const int64_t pixels=int64_t(length)*destination_scale/256;
            const auto physical_span=static_cast<float>(double(span)*source_scale/256);
            if (pixels<=0 || pixels>INT32_MAX || span<=0 ||
                std::abs(physical_span-static_cast<float>(pixels))>=0.001 ||
                (bilinear && !pixel_aligned(static_cast<float>(double(start)*source_scale/256)))) return false;
            if (std::abs(double(start))>INT32_MAX/4 || double(span)>INT32_MAX/4) return false;
            // The integer path rounds and clips against the physical extent before scaling the edges.
            const auto first=static_cast<int64_t>(start+0.5f);
            const auto last=first+static_cast<int64_t>(span+0.5);
            const auto source_extent=bitmap_physical_extent(extent,factor);
            const auto clipped_first=std::max<int64_t>(0,first);
            const auto clipped_last=std::min<int64_t>(last,source_extent);
            if (clipped_first>=clipped_last) return false;
            const auto adjusted_origin=origin+clipped_first-first;
            const auto scaled_end=clipped_last*source_scale;
            const auto scaled_first=clipped_first*source_scale/256;
            const auto scaled_last=scaled_end/256;
            if (std::abs(adjusted_origin)>INT32_MAX/destination_scale || scaled_end>INT32_MAX ||
                scaled_last<=scaled_first) return false;
            const auto dest_pos=adjusted_origin*destination_scale/256;
            const auto visible_first=scaled_first+std::max<int64_t>(0,-dest_pos);
            const auto visible_last=std::min(scaled_last,visible_first+dest_extent-std::max<int64_t>(0,dest_pos));
            if (visible_first>=visible_last) return true;
            if (!flipped) return visible_last<=source_extent;
            // WDL clips to the destination before indexing flipped rows relative to the logical height.
            return visible_last<=extent && extent-visible_first<=source_extent;
          };
          return axis(x,w,sx,sw,source->getWidth(),bitmap_physical_extent(dest->getWidth(),dest_factor),false) &&
            axis(y,h,sy,sh,source->getHeight(),bitmap_physical_extent(dest->getHeight(),dest_factor),scaled_flipped);
        };
        if (!same_extent && !scaled_integer_copy())
          invalid("Channel copy requires WDL's integer blit path");
        // The integer channel-copy path uses alpha only as a zero/nonzero switch.
        alpha=1;
      }
      check_scaled_blit(dest,source,x,y,w,h,sx,sy,sw,sh,mode,true);
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_WDL_VirtualWnd_ScaledBlitBG)>) {
    if (task.api=="WDL_VirtualWnd_ScaledBlitBG") {
      const auto& [dest,bg,x,y,w,h,cx,cy,cw,ch,alpha,mode]=native;
      if (!bg || !bg->bgimage) {
        ++task.calls;
        return false;
      }
      auto& bitmap=*bg->bgimage;
      const auto endpoint=[](int origin,int span) {
        const auto end=int64_t(origin)+span;
        if (end>INT32_MAX) invalid("Virtual background rectangle exceeds SDK integer arithmetic");
        return static_cast<int>(end);
      };
      const int right=endpoint(x,w), bottom=endpoint(y,h);
      const int clip_right=endpoint(cx,cw), clip_bottom=endpoint(cy,ch);
      const bool draws_outside=!(mode&WDL_VWND_SCALEDBLITBG_IGNORE_OUTSIDE) &&
        std::max({bg->bgimage_lt_out[0],bg->bgimage_lt_out[1],
                  bg->bgimage_rb_out[0],bg->bgimage_rb_out[1]})>1;
      const bool disjoint=cx>=right || cy>=bottom || x>=clip_right || y>=clip_bottom;
      const auto outside_safe_extent=[](int value) { return std::abs(int64_t(value))>32760; };
      const bool distant_sliced_clip=disjoint && bg->bgimage_lt[0] &&
        (outside_safe_extent(x) || outside_safe_extent(y) ||
         outside_safe_extent(right) || outside_safe_extent(bottom) ||
         outside_safe_extent(cx) || outside_safe_extent(cy) ||
         outside_safe_extent(clip_right) || outside_safe_extent(clip_bottom));
      if (!draws_outside && (!cw || !ch || distant_sliced_clip)) {
        ++task.calls;
        return false;
      }
      const auto blend=mode&LICE_BLIT_MODE_MASK;
      // All 16 opaque flags suppress source alpha, including in sliced backgrounds.
      const bool source_alpha=(mode&LICE_BLIT_USE_ALPHA) && (bg->bgimage_noalphaflags&0xffff)!=0xffff;
      // A sliced background can disable source alpha for individual regions.
      if ((!safe_lice_blend_gain(blend,alpha,false) || (source_alpha && !safe_lice_blend_gain(blend,alpha,true))) &&
          !(source_alpha && !bg->bgimage_lt[0] && !disjoint &&
            safe_scaled_source_alpha_gain(task,dest,&bitmap,mode,alpha)))
        invalid("Virtual background gain exceeds WDL blend arithmetic");
      if (!bg->bgimage_lt[0]) {
        const int left=std::max(x,cx), top=std::max(y,cy);
        const auto width=int64_t(std::min(right,clip_right))-left;
        const auto height=int64_t(std::min(bottom,clip_bottom))-top;
        const auto source_x=int64_t(left)-x, source_y=int64_t(top)-y;
        if (disjoint && std::max({std::abs(int64_t(left)),std::abs(int64_t(top)),
            std::abs(width),std::abs(height),source_x,source_y})>32760) {
          ++task.calls;
          return false;
        }
        if (width<INT32_MIN || height<INT32_MIN || source_x>INT32_MAX || source_y>INT32_MAX)
          invalid("Virtual background clipping exceeds SDK arithmetic");
        const float scale_x=float(bitmap.getWidth())/w, scale_y=float(bitmap.getHeight())/h;
        check_scaled_blit(dest,&bitmap,left,top,static_cast<int>(width),static_cast<int>(height),
          float(source_x)*scale_x,float(source_y)*scale_y,float(width)*scale_x,float(height)*scale_y,mode);
      } else {
        const auto advisory=dest->Extended(LICE_EXT_GET_ADVISORY_SCALING,nullptr);
        const auto dpi=advisory<1 ? 256 : advisory;
        const auto draw_scale=std::max<intptr_t>(256,dest->Extended(LICE_EXT_GET_SCALING,nullptr));
        const auto scaling=bitmap.Extended(LICE_EXT_GET_SCALING,nullptr);
        const auto source_scale=scaling>0 && !(mode&LICE_BLIT_IGNORE_SCALING) ? scaling : 256;
        const auto fit_margins=[](int64_t span,int64_t leading,int64_t trailing) {
          const auto total=leading+trailing;
          if (total>span) {
            leading=span*leading/total;
            trailing=span-leading;
          }
          return std::pair{leading,trailing};
        };
        const auto axis=[&](int start,int limit,int clip_start,int clip_limit,int span,int source_extent,
                            int leading,int trailing,int outside_leading,int outside_trailing) {
          const int64_t margin=std::max({leading,trailing,outside_leading,outside_trailing});
          const auto checked_product=[&](int64_t a,int64_t b,int64_t maximum) {
            return !b || a<=maximum/b;
          };
          if (!checked_product(margin-1,dpi,INT32_MAX) ||
              (int64_t(leading)+trailing-2>span && !checked_product(span,leading-1,INT32_MAX)))
            invalid("Virtual background source or margins exceed WDL arithmetic");
          const auto [first,last]=fit_margins(span,leading-1,trailing-1);
          const auto center=span-((first*dpi)>>8)-((last*dpi)>>8);
          const auto clip=std::max<int64_t>(0,std::min(limit,clip_limit)-int64_t(std::max(start,clip_start)));
          const bool clipped_source=dpi<=1024 && center>0 &&
            checked_product(margin,source_scale,32759*256LL) &&
            double(source_extent)*clip/center*source_scale/256<32759;
          if (!clipped_source && !checked_product(source_extent,source_scale,32759*256LL))
            invalid("Virtual background source or margins exceed WDL arithmetic");
          const auto padding=(margin-1)*dpi/256;
          const int64_t low=std::min(start,clip_start)-padding;
          const int64_t high=std::max(limit,clip_limit)+padding;
          return checked_product(std::max({std::abs(low),std::abs(high),high-low}),draw_scale,INT32_MAX);
        };
        const bool bounded_x=axis(x,right,cx,clip_right,w,bitmap.getWidth(),bg->bgimage_lt[0],bg->bgimage_rb[0],
                                  bg->bgimage_lt_out[0],bg->bgimage_rb_out[0]);
        const bool bounded_y=axis(y,bottom,cy,clip_bottom,h,bitmap.getHeight(),bg->bgimage_lt[1],bg->bgimage_rb[1],
                                  bg->bgimage_lt_out[1],bg->bgimage_rb_out[1]);
        if (!bounded_x || !bounded_y) {
          const auto exceed=[] { invalid("Virtual background destination exceeds WDL arithmetic"); };
          const bool skip_inside=mode&WDL_VWND_SCALEDBLITBG_IGNORE_INSIDE;
          const bool skip_outside=mode&WDL_VWND_SCALEDBLITBG_IGNORE_OUTSIDE;
          const bool skip_sides=mode&WDL_VWND_SCALEDBLITBG_IGNORE_LR;
          struct SliceClip { int origin,length; float source,span; bool exterior; };
          const auto slice_clips=[&](int start,int end,int clip_start,int clip_end,int extent,
                                     int leading,int trailing,int outside_leading,int outside_trailing,bool merge_sides) {
            const int leading_band=outside_leading-1,trailing_band=outside_trailing-1;
            const int64_t before=(int64_t(leading_band)*dpi)>>8,after=(int64_t(trailing_band)*dpi)>>8;
            const auto [fitted_leading,fitted_trailing]=fit_margins(int64_t(end)-start,leading-1,trailing-1);
            const auto center_start=start+((fitted_leading*dpi)>>8);
            const auto center_end=end-((fitted_trailing*dpi)>>8);
            const auto low=std::min(int64_t(std::min(start,clip_start))-before,center_end);
            const auto high=std::max(int64_t(std::max(end,clip_end))+after,center_start);
            if (low<INT32_MIN || high>INT32_MAX || high-low>INT32_MAX) exceed();
            const int first=std::max(start,clip_start), last=std::min(end,clip_end);
            const int center_source=leading+leading_band,center_span=extent-center_source-trailing-trailing_band;
            if (last<=first || center_span<=0) exceed();
            const auto clip_slice=[&](int64_t lo,int64_t hi,int source,int length,int64_t extend_first=0,
                                       int64_t extend_last=0) -> SliceClip {
              const auto clipped_lo=std::max(first-extend_first,lo), clipped_hi=std::min(last+extend_last,hi);
              if (clipped_hi<=clipped_lo) return {};
              // WDL clips the two sides in order before rounding the source rectangle to floats.
              const double ratio=double(length)/(hi-lo);
              const double skipped=ratio*(clipped_lo-lo);
              const double width=length-skipped-ratio*(hi-clipped_hi);
              return {static_cast<int>(clipped_lo),static_cast<int>(clipped_hi-clipped_lo),
                static_cast<float>(source+skipped),static_cast<float>(std::max(width,0.0005)),extend_first!=0 || extend_last!=0};
            };
            if (merge_sides) return std::array<SliceClip,5>{clip_slice(start,end,center_source,center_span)};
            // WDL skips the empty center when the scaled margins overlap and clips each margin separately.
            return std::array{clip_slice(start-before,start,1,leading_band,before),
              clip_slice(start,center_start,1+leading_band,leading-1),
              clip_slice(center_start,center_end,center_source,center_span),
              clip_slice(center_end,end,extent-trailing-trailing_band,trailing-1),
              clip_slice(end,end+after,extent-trailing_band-1,trailing_band,0,after)};
          };
          const auto horizontal=slice_clips(x,right,cx,clip_right,bitmap.getWidth(),bg->bgimage_lt[0],bg->bgimage_rb[0],
                                         bg->bgimage_lt_out[0],bg->bgimage_rb_out[0],skip_sides);
          const auto vertical=slice_clips(y,bottom,cy,clip_bottom,bitmap.getHeight(),bg->bgimage_lt[1],bg->bgimage_rb[1],
                                       bg->bgimage_lt_out[1],bg->bgimage_rb_out[1],false);
          for (const auto& row:vertical) for (const auto& column:horizontal) {
            const bool exterior=row.exterior || column.exterior;
            if (!row.length || !column.length || (exterior && skip_outside) || (!exterior && skip_inside && !skip_sides))
              continue;
            check_scaled_blit(dest,&bitmap,column.origin,row.origin,column.length,row.length,
              column.source,row.source,column.span,row.span,mode);
          }
        }
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_ThickFLine)>) {
    if (task.api=="LICE_ThickFLine") {
      auto& [bitmap,x1,y1,x2,y2,color,alpha,mode,width]=native;
      const auto blend=mode&LICE_BLIT_MODE_MASK;
      const bool known_blend=blend<=LICE_BLIT_MODE_HSVADJ;
      const double quantized_gain=std::trunc(double(alpha)*256);
      if (!bitmap || width<=0 || quantized_gain==0) {
        ++task.calls;
        return nullptr;
      }
      const auto same_side=[](double a,double b,double limit) {
        return (a<0 && b<0) || (a>=limit && b>=limit);
      };
      const auto scaling=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      const double numerical_limit=std::sqrt(std::numeric_limits<double>::max())/16.;
      const auto magnitude=std::max({std::abs(x1),std::abs(y1),std::abs(x2),std::abs(y2)});
      const auto physical_width=bitmap_physical_extent(bitmap->getWidth(),scaling);
      const auto physical_height=bitmap_physical_extent(bitmap->getHeight(),scaling);
      const bool scale_coordinates=scaling>0 && !(mode&LICE_BLIT_IGNORE_SCALING);
      const double factor=scale_coordinates ? double(scaling)/256 : 1;
      const auto wy=[&](double y){ return (bitmap->isFlipped() ? bitmap->getHeight()-1-y : y)*factor; };
      double ax=x1*factor,bx=x2*factor,ay=wy(y1),by=wy(y2);
      if (width==1) {
        // WDL calls the integer line rasterizer after narrowing the coordinates to float.
        const auto thin_coordinate=[factor](double coordinate) {
          if (std::abs(coordinate)>std::numeric_limits<float>::max())
            invalid("One-pixel line endpoint exceeds WDL integer conversion");
          const auto integral=std::trunc(double(static_cast<float>(coordinate)));
          if (integral<INT32_MIN || integral>INT32_MAX)
            invalid("One-pixel line endpoint exceeds WDL integer conversion");
          return std::clamp(std::trunc(integral*factor),double(INT32_MIN),double(INT32_MAX));
        };
        ax=thin_coordinate(x1);
        bx=thin_coordinate(x2);
        ay=thin_coordinate(y1);
        by=thin_coordinate(y2);
        if (bitmap->isFlipped()) {
          ay=physical_height-1.-ay;
          by=physical_height-1.-by;
          if (ay>INT32_MAX || by>INT32_MAX)
            invalid("One-pixel line endpoint exceeds WDL bitmap flip arithmetic");
        }
        if (same_side(ax,bx,physical_width) || same_side(ay,by,physical_height)) {
          ++task.calls;
          return nullptr;
        }
        const auto clips_safely=[](double a,double b,int extent) {
          return std::max({a,b,double(extent)})-std::min({a,b,0.})<=INT32_MAX;
        };
        if (!clips_safely(ax,bx,physical_width) || !clips_safely(ay,by,physical_height)) {
          if (scaling>0 || bitmap->getDC()) invalid("One-pixel line exceeds WDL integer clipping arithmetic");
          validate_lice_clip(static_cast<int>(ax),static_cast<int>(ay),static_cast<int>(bx),static_cast<int>(by),
                             0,0,physical_width,physical_height);
        }
      }
      if (width!=1 && (same_side(ax,bx,physical_width) || same_side(ay,by,physical_height))) {
        ++task.calls;
        return nullptr;
      }
      // WDL converts gain to an integer even if the blend selects no raster kernel.
      if (quantized_gain<INT32_MIN || quantized_gain>INT32_MAX)
        invalid("Thick line gain exceeds WDL antialias or blend arithmetic");
      if (known_blend && (!safe_lice_blend_gain(blend,alpha,false) || std::abs(quantized_gain)>INT32_MAX/255)) {
        const bool horizontal=ay==by,vertical=ax==bx;
        const auto center=horizontal ? ay : ax;
        const int extent=horizontal ? physical_height : physical_width;
        const bool copy=blend==LICE_BLIT_MODE_COPY && safe_lice_blend_gain(blend,alpha,false);
        const bool add=blend==LICE_BLIT_MODE_ADD;
        if (width==1 || (!copy && !add) || horizontal==vertical ||
            !std::isfinite(center) || center<0 || center>=extent-1)
          invalid("Thick line gain exceeds WDL antialias or blend arithmetic");
        // Axis-aligned strokes keep the same coverage on every step, even after clipping.
        const int fraction=static_cast<int>((center-std::floor(center))*256);
        const int channel=add ? static_cast<int>(std::max({LICE_GETR(color),LICE_GETG(color),LICE_GETB(color),LICE_GETA(color)})) : 0;
        if (std::abs(quantized_gain)*std::max({fraction,255-fraction,channel})>INT32_MAX)
          invalid("Thick line gain exceeds WDL antialias or blend arithmetic");
      }
      const bool distant=magnitude*factor>numerical_limit;
      if (distant) {
        const double multiplier=scale_coordinates ? double(scaling) : 1;
        if (magnitude>std::numeric_limits<double>::max()/4/multiplier)
          invalid("Thick line endpoints exceed WDL clipping arithmetic");
      }
      auto span=double(std::max(physical_width,physical_height));
      // The visible interval can disappear when subtracting nearly equal ratios for distant endpoints.
      if (!distant && (width!=1 || scaling<=0)) {
        double first=0,last=1;
        const auto clip_axis=[&](double start,double end,int extent) {
          const double change=end-start;
          if (change==0) return start>=-1 && start<=extent;
          const auto [enter,exit]=std::minmax({(-1-start)/change,(extent-start)/change});
          first=std::max(first,enter);
          last=std::min(last,exit);
          return first<=last;
        };
        if (clip_axis(ax,bx,physical_width) && clip_axis(ay,by,physical_height))
          span=std::min(span,4+std::ceil(std::max(std::abs(bx-ax),std::abs(by-ay))*(last-first)));
        else span=0;
      }
      const bool steep=std::abs(by-ay)>=std::abs(bx-ax);
      const int cross_extent=steep ? physical_width : physical_height;
      // When both antialiased edges fall outside the bitmap, every cross-axis pixel receives full coverage.
      if (width>1 && known_blend) width=static_cast<int>(std::min<int64_t>(width,2*int64_t(cross_extent)+4));
      const int cross_stride=steep ? 1 : std::max(1,bitmap->getRowSpan());
      constexpr uint64_t work_budget=16*1024*1024;
      const auto over_budget=[&] { return width/2>INT32_MAX/cross_stride || width*span>work_budget; };
      const bool straight=steep ? ax==bx : ay==by;
      const bool solid_blend=known_blend;
      const bool slow_blend=blend==LICE_BLIT_MODE_DODGE || blend==LICE_BLIT_MODE_OVERLAY || blend==LICE_BLIT_MODE_HSVADJ;
      const auto clipped_limit=[&] {
        const bool copy=blend==LICE_BLIT_MODE_COPY;
        if (!known_blend || quantized_gain<1 || quantized_gain>256) return work_budget;
        const bool system=scaling>0 || bitmap->getDC()!=nullptr;
        if (system && (bitmap->isFlipped() || !owned_system_bitmap(task,bitmap))) return work_budget;
        const auto limit=!system && straight && copy && quantized_gain==256 ? 2*work_budget : work_budget+work_budget/4;
        return std::min(bitmap_pixel_budget(task),limit);
      };
      const auto checked_pixels=[&] {
        const auto storage=bitmap_pixels(task,bitmap,bitmap->getBits());
        if (storage.width!=physical_width || storage.height!=physical_height)
          invalid("Clipped thick line does not fit bitmap storage");
        return storage;
      };
      const auto exact_copy=[blend](double weight) {
        return blend==LICE_BLIT_MODE_COPY && (weight==64 || weight==128 || weight==192);
      };
      const auto copy_pixel=[color](LICE_pixel dest,int weight) {
        const auto mix=[weight](int source,int target) { return source+((target-source)*(256-weight))/256; };
        return LICE_RGBA(mix(LICE_GETR(color),LICE_GETR(dest)),mix(LICE_GETG(color),LICE_GETG(dest)),
                         mix(LICE_GETB(color),LICE_GETB(dest)),mix(LICE_GETA(color),LICE_GETA(dest)));
      };
      const auto fill_span=[&](decltype(sdk_LICE_FillRect) fill,const std::optional<BitmapPixels>& pixels,
                               int x,int y,int w,int h,int weight) {
        if (exact_copy(weight)) {
          // FillRect rounds each input separately for these gains. ThickFLine rounds the channel difference.
          for (int row=y;row<y+h;++row) {
            auto* dest=pixels->bits+row*pixels->stride+x;
            for (int col=0;col<w;++col) dest[col]=copy_pixel(dest[col],weight);
          }
          return;
        }
        // A zero-weight HSV edge still round-trips RGB and writes source alpha.
        const auto tint=weight ? color : LICE_RGBA(128,128,128,LICE_GETA(color));
        fill(bitmap,x,bitmap->isFlipped()?physical_height-y-h:y,w,h,tint,float(weight ? weight : 1)/256,
             blend|LICE_BLIT_IGNORE_SCALING);
      };
      const auto paint=[&](uint64_t work,uint64_t host_budget,const auto& draw) {
        if (!host_budget) {
          // Exact COPY weights require a pixel loop even for a rectangular span after clipping.
          if (work>4*1024*1024 && exact_copy(quantized_gain) &&
              work<=work_budget-task.thick_line_copy_pixels) {
            task.check();
            task.thick_line_copy_pixels+=work;
            task.interact(draw);
          } else draw();
          return;
        }
        if (task.thick_line_host_pixels>host_budget || work>host_budget-task.thick_line_host_pixels)
          invalid("Thick lines exceed the native task drawing-work budget");
        task.check();
        task.thick_line_host_pixels+=work;
        task.interact(draw);
      };
      std::optional<std::array<double,4>> clipped_diagonal;
      std::optional<std::pair<double,double>> diagonal_span;
      if (width>1 && !straight && (distant || (solid_blend && over_budget()))) {
        const double right=physical_width-1,bottom=physical_height-1;
        enum Edge { left=1, right_edge=2, top=4, bottom_edge=8 };
        const auto edges=[&](double x,double y) {
          return (x<0 ? left : x>=right ? right_edge : 0) | (y<0 ? top : y>=bottom ? bottom_edge : 0);
        };
        double clip_ax=ax,clip_ay=ay,clip_bx=bx,clip_by=by;
        for (int step=0;step<=32;++step) {
          const int first=edges(clip_ax,clip_ay),last=edges(clip_bx,clip_by);
          if (first&last) {
            if (distant) {
              ++task.calls;
              return nullptr;
            }
            break;
          }
          if (!(first|last)) {
            clipped_diagonal=std::array{clip_ax,clip_ay,clip_bx,clip_by};
            const double along=steep?std::abs(clip_by-clip_ay):std::abs(clip_bx-clip_ax);
            const double across=steep?std::abs(clip_bx-clip_ax):std::abs(clip_by-clip_ay);
            if (distant) {
              if (along<=0) invalid("Distant thick line exceeds WDL stepping arithmetic");
              if (across>along) {
                double start=steep?clip_ay:clip_ax, end=steep?clip_by:clip_bx;
                double cross_start=steep?clip_ax:clip_ay, cross_end=steep?clip_bx:clip_by;
                if (start>end) { std::swap(start,end); std::swap(cross_start,cross_end); }
                const double first_step=std::ceil(start),last_step=std::floor(end);
                const double slope=(cross_end-cross_start)/(end-start);
                const double advance=std::trunc(std::abs(slope)*65536.0);
                const double cross=cross_start+(first_step-start)*slope;
                if (first_step>last_step || advance>INT32_MAX-65535 || !std::isfinite(cross) || cross<0 || cross>=cross_extent)
                  invalid("Distant thick line exceeds WDL stepping arithmetic");
                const int fraction=static_cast<int>((cross-std::floor(cross))*65536.0);
                const int initial_error=slope<0 ? 65535-fraction : fraction;
                // WDL carries the fractional cursor once per step, so excess accumulates.
                const double steps=last_step-first_step;
                const double drift=std::max(0.,advance-65536.)*steps;
                const double center=std::trunc(cross)+(slope<0);
                const double final_center=center+(slope<0 ? -1 : 1)*steps;
                if (drift>65535-initial_error || final_center<0 || final_center>=cross_extent || center>=cross_extent)
                  invalid("Distant thick line exceeds WDL antialias weight arithmetic");
              }
            }
            // The inward high-edge rounding can make the original stepping axis slightly shorter.
            // A two-pixel excess keeps the native fixed-point accumulator bounded over the visible span.
            if (int64_t(width)>=2*int64_t(cross_extent)+4 && along>0 &&
                (across<=along || (along>=1 && across<=along+2)))
              diagonal_span=steep ? std::minmax(clip_ay,clip_by) : std::minmax(clip_ax,clip_bx);
            break;
          }
          const int edge=first?first:last;
          double x,y;
          const double dx=clip_bx-clip_ax,dy=clip_by-clip_ay;
          // WDL resolves Y before X and positions a high-edge endpoint one pixel inside.
          if (edge&bottom_edge) { x=clip_ax+dx*(bottom-clip_ay)/dy; y=bottom-1; }
          else if (edge&top) { x=clip_ax+dx*clip_ay/-dy; y=0; }
          else if (edge&right_edge) { x=right-1; y=clip_ay+dy*(right-clip_ax)/dx; }
          else { x=0; y=clip_ay+dy*clip_ax/-dx; }
          if (!std::isfinite(x) || !std::isfinite(y)) break;
          if (first) { clip_ax=x; clip_ay=y; }
          else { clip_bx=x; clip_by=y; }
        }
        if (distant && !clipped_diagonal)
          invalid("Distant thick line exceeds WDL clipping arithmetic");
        if (!solid_blend || !over_budget()) {
          clipped_diagonal.reset();
          diagonal_span.reset();
        }
      }
      bool saturated=diagonal_span.has_value();
      if (width>1 && over_budget() && straight) {
        const double center=steep ? ax : ay;
        if (center>=0 && center<cross_extent) {
          const auto pixel=static_cast<int64_t>(center);
          const int along_limit=(steep ? physical_height : physical_width)-1;
          const auto [start,end]=steep ? std::minmax(ay,by) : std::minmax(ax,bx);
          const double low=std::max(start,0.0), high=end<along_limit ? end : along_limit-1.0;
          const int64_t left_edge=pixel-width/2, right_edge=left_edge+width;
          if (solid_blend && center<cross_extent-1 && low<high &&
              (left_edge>=0 || right_edge<cross_extent)) {
            const int first=static_cast<int>(std::ceil(low)), last=static_cast<int>(std::floor(high));
            const int length=last-first+1;
            const auto visible=std::min<int64_t>(right_edge+1,cross_extent)-std::max<int64_t>(left_edge,0);
            const auto fill=reinterpret_cast<decltype(sdk_LICE_FillRect)>(task.host.native_function("LICE_FillRect"));
            const auto work=uint64_t(std::max(0,length))*std::max<int64_t>(0,visible);
            const auto limit=clipped_limit();
            if (fill && work>0 && work<=limit) {
              // A straight stroke uses the same 8-bit AA weights across its entire span.
              const int fraction=static_cast<int>((center-pixel)*256.0);
              const int gain=static_cast<int>(alpha*256.f);
              const int leading=gain==256 ? 255-fraction : (gain*(255-fraction))>>8;
              const int trailing=gain==256 ? fraction : (gain*fraction)>>8;
              std::optional<BitmapPixels> pixels;
              if (exact_copy(leading) || exact_copy(gain) || exact_copy(trailing) || work>work_budget)
                pixels=checked_pixels();
              const auto stripe=[&](int64_t begin,int64_t end,int weight) {
                const int from=static_cast<int>(std::max<int64_t>(begin,0));
                const int to=static_cast<int>(std::min<int64_t>(end,cross_extent));
                if (from>=to || (!weight && blend!=LICE_BLIT_MODE_HSVADJ)) return;
                const int x=steep?from:first, y=steep?first:from;
                const int w=steep?to-from:length, h=steep?length:to-from;
                fill_span(fill,pixels,x,y,w,h,weight);
              };
              paint(work,work>work_budget ? limit : slow_blend ? work_budget : 0,[&] {
                ++task.calls;
                stripe(left_edge,left_edge+1,leading);
                stripe(left_edge+1,right_edge,gain);
                stripe(right_edge,right_edge+1,trailing);
              });
              task.check();
              return nullptr;
            }
          }
          // A constant cross-axis position permits a tighter cap with both AA endpoints still outside.
          const auto full_coverage_width=2*std::max(pixel+1,int64_t(cross_extent)-pixel);
          saturated=width>=full_coverage_width;
          width=static_cast<int>(std::min<int64_t>(width,full_coverage_width));
        }
      }
      if (saturated && solid_blend && (straight || blend!=LICE_BLIT_MODE_COPY || alpha==1)) {
        const std::pair<double,double> original=steep ? std::minmax(ay,by) : std::minmax(ax,bx);
        const auto [start,end]=diagonal_span.value_or(original);
        const int along_limit=(steep ? physical_height : physical_width)-1;
        const double center=steep ? ax : ay;
        if (along_limit>0 && (diagonal_span || center<cross_extent-1) && start<along_limit && end>=0) {
          // WDL clips the far endpoint one pixel before the exclusive edge.
          const double clipped_start=std::max(start,0.0);
          const double clipped_end=end<along_limit ? end : along_limit-1.0;
          const auto [low,high]=std::minmax(clipped_start,clipped_end);
          const int first=static_cast<int>(std::ceil(low)), last=static_cast<int>(std::floor(high));
          const int length=last-first+1;
          const auto fill=reinterpret_cast<decltype(sdk_LICE_FillRect)>(task.host.native_function("LICE_FillRect"));
          const auto work=uint64_t(std::max(0,length))*cross_extent;
          const auto limit=straight ? clipped_limit() : work_budget;
          if (fill && low<high && length>0 && work<=limit) {
            const int gain=static_cast<int>(quantized_gain);
            std::optional<BitmapPixels> pixels;
            if (exact_copy(gain) || work>work_budget) pixels=checked_pixels();
            paint(work,work>work_budget ? limit : slow_blend ? work_budget : 0,[&] {
              ++task.calls;
              // ThickFLine ignores source alpha and blends each covered pixel once.
              fill_span(fill,pixels,steep?0:first,steep?first:0,steep?physical_width:length,
                        steep?length:physical_height,gain);
            });
            task.check();
            return nullptr;
          }
        }
      }
      if (clipped_diagonal) {
        auto [x0,y0,xn,yn]=*clipped_diagonal;
        double a0=steep?y0:x0, a1=steep?yn:xn;
        double b0=steep?x0:y0, b1=steep?xn:yn;
        if (a0>a1) { std::swap(a0,a1); std::swap(b0,b1); }
        const int first=static_cast<int>(std::ceil(a0)),last=static_cast<int>(std::floor(a1));
        const double da=a1-a0,db=b1-b0;
        const double slope=da>0 ? db/da : 0;
        const double fixed_step=std::abs(slope)*65536.0;
        if (da>0 && first<=last && fixed_step<=INT32_MAX-65535) {
          if (first<0 || last>=(steep ? physical_height : physical_width))
            invalid("Clipped thick line does not fit bitmap storage");
          const auto fill=reinterpret_cast<decltype(sdk_LICE_FillRect)>(task.host.native_function("LICE_FillRect"));
          if (!fill) throw Error("NATIVE_UNAVAILABLE","Host bitmap fill is unavailable");
          const double cross=b0+(first-a0)*slope;
          const int direction=db<0 ? -1 : 1;
          const int advance=static_cast<int>(fixed_step);
          const int fraction_error=static_cast<int>((cross-std::floor(cross))*65536.0);
          const int initial_error=direction<0 ? 65535-fraction_error : fraction_error;
          // The SDK chooses the stepping axis before clipping and carries at most once per step.
          if (int64_t(std::max(0,advance-65536))*(last-first)>65535-initial_error)
            invalid("Clipped thick line exceeds WDL antialias weight arithmetic");
          const int gain=static_cast<int>(alpha*256.f);
          const auto spans=[&](const auto& visit) {
            int center=static_cast<int>(cross)+(direction<0);
            int error=initial_error;
            for (int at=first;at<=last;++at) {
              const int64_t edge=center-(width/2)*direction, opposite=edge+int64_t(width)*direction;
              const auto [low,high]=std::minmax(edge,opposite);
              const int fraction=error>>8;
              const int lead=gain==256 ? 255-fraction : (gain*(255-fraction))>>8;
              const int trail=gain==256 ? fraction : (gain*fraction)>>8;
              visit(at,low,low+1,direction>0?lead:trail);
              visit(at,low+1,high,gain);
              visit(at,high,high+1,direction>0?trail:lead);
              error+=advance;
              if (error>=65536) { error-=65536; center+=direction; }
            }
          };
          uint64_t work=0;
          const auto limit=clipped_limit();
          const auto span_bounds=[&](int64_t start,int64_t end,int weight) {
            if (!weight && blend!=LICE_BLIT_MODE_HSVADJ) return std::pair<int,int>{0,0};
            return std::pair{static_cast<int>(std::clamp<int64_t>(start,0,cross_extent)),
                             static_cast<int>(std::clamp<int64_t>(end,0,cross_extent))};
          };
          spans([&](int at,int64_t start,int64_t end,int weight) {
            if ((at-first)%1024==0) task.check();
            const auto [from,to]=span_bounds(start,end,weight);
            if (to>from) work+=uint64_t(to-from)+1;
            if (work>limit) invalid("Thick line exceeds WDL drawing arithmetic or work budget");
          });
          std::optional<BitmapPixels> pixels;
          if (blend==LICE_BLIT_MODE_COPY || work>work_budget) pixels=checked_pixels();
          paint(work,limit,[&] {
            ++task.calls;
            if (work>work_budget && !steep) {
              // The interior endpoints are monotonic along X, so each visible row contains one interval.
              // AA edge pixels are disjoint from the interior and retain their original weights.
              const int columns=last-first+1;
              std::vector<std::pair<int,int>> interiors(columns);
              spans([&](int at,int64_t start,int64_t end,int weight) {
                const auto [from,to]=span_bounds(start,end,weight);
                if (weight==gain) {
                  const int column=direction>0 ? at-first : last-at;
                  interiors[column]={from,to};
                } else if (to>from) {
                  if (blend==LICE_BLIT_MODE_COPY) {
                    auto& pixel=pixels->bits[from*pixels->stride+at];
                    pixel=copy_pixel(pixel,weight);
                  } else fill_span(fill,pixels,at,from,1,1,weight);
                }
              });
              int begin=0,end=0;
              for (int y=interiors.front().first;y<interiors.back().second;++y) {
                while (begin<columns && interiors[begin].second<=y) ++begin;
                while (end<columns && interiors[end].first<=y) ++end;
                if (end<=begin) continue;
                const int x=direction>0 ? first+begin : last-end+1;
                const int count=end-begin;
                if (blend!=LICE_BLIT_MODE_COPY) {
                  fill_span(fill,pixels,x,y,count,1,gain);
                  continue;
                }
                auto* row=pixels->bits+y*pixels->stride+x;
                if (gain==256) std::fill_n(row,count,color);
                else for (int i=0;i<count;++i) row[i]=copy_pixel(row[i],gain);
              }
              return;
            }
            spans([&](int at,int64_t start,int64_t end,int weight) {
              const auto [from,to]=span_bounds(start,end,weight);
              if (to<=from) return;
              const int x=steep?from:at, y=steep?at:from;
              const int w=steep?to-from:1, h=steep?1:to-from;
              fill_span(fill,pixels,x,y,w,h,weight);
            });
          });
          task.check();
          return nullptr;
        }
      }
      if (over_budget())
        invalid("Thick line exceeds WDL drawing arithmetic or work budget");
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_GetTrackMIDILyrics)>) {
    if (task.api=="GetTrackMIDILyrics") {
      auto& text=slots[2];
      register_text_buffer(task,text);
      ++task.calls;
      const auto initial=text.registered_text;
      const bool found=address(std::get<0>(native),std::get<1>(native),text.registered_text,&text.registered_size);
      task.check();
      if (text.registered_size<0 || (!text.output_owner && text.registered_size>262144))
        throw Error("NATIVE_BUFFER_SIZE","Host lyric text exceeds the output limit");
      if (text.output_owner)
        check_document_buffer_budget(task,text.output_owner.get(),std::max(text.output_owner->size(),static_cast<size_t>(text.registered_size)));
      Json lyrics="";
      size_t contents=0;
      if (text.registered_size>0) {
        if (!text.registered_text || (text.registered_text==initial &&
            static_cast<size_t>(text.registered_size)>text.buffer.size()))
          throw Error("NATIVE_RESULT","Invalid host lyric buffer");
        const char* begin=text.registered_text;
        const auto* terminator=std::find(begin,begin+text.registered_size,char(0));
        contents=static_cast<size_t>(terminator-begin);
        if (text.output_owner && contents>=262144) lyrics=args[2];
        else {
          const std::string copy(begin,terminator);
          lyrics=utf8(copy.c_str(),copy.size()+1);
        }
      }
      if (text.output_owner) {
        const auto bytes=static_cast<size_t>(text.registered_size);
        const size_t capacity=std::max({text.output_owner->size(),bytes,contents+1});
        check_document_buffer_budget(task,text.output_owner.get(),capacity);
        std::vector<char> snapshot=*text.output_owner;
        snapshot.resize(capacity);
        if (bytes) std::copy_n(text.registered_text,bytes,snapshot.begin());
        if (contents==bytes) snapshot[contents]='\0';
        *text.output_owner=std::move(snapshot);
        const auto& token=args[2].at("handle").get_ref<const std::string&>();
        auto& registered=*task.handles.registrations.at(token);
        if (registered.needbig_order && text.registered_text!=initial)
          registered.needbig_native_storage=true;
      }
      return {{"returnValue",found},{"out",{
        {"bufOutWantNeedBig",std::move(lyrics)},
        {"bufOutWantNeedBig_sz",text.registered_size}
      }}};
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_ClipLine)>) {
    if (task.api=="LICE_ClipLine") {
      const auto [x1,y1,x2,y2,left,top,right,bottom]=native;
      // WDL subtracts the rectangle origin and clips using signed integer differences.
      const auto [min_x,max_x]=std::minmax({*x1,*x2,left,right});
      const auto [min_y,max_y]=std::minmax({*y1,*y2,top,bottom});
      const int64_t span_x=int64_t(max_x)-min_x, span_y=int64_t(max_y)-min_y;
      if (span_x>=INT32_MAX || span_y>=INT32_MAX || left>=right || top>=bottom)
        validate_lice_clip(*x1,*y1,*x2,*y2,left,top,right,bottom);
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_Blur)>) {
    if (task.api=="LICE_Blur") {
      auto& [dest,src,dstx,dsty,srcx,srcy,width,height]=native;
      const auto clip=[](int& dst,int& start,int& length,int dst_extent,int src_extent) {
        const int64_t first=std::max(start,0)+std::max<int64_t>(-int64_t(dst),0);
        const int64_t last=std::min<int64_t>(src_extent,int64_t(start)+length);
        const int target=std::max(dst,0);
        const int64_t visible=std::min(last-first,int64_t(dst_extent)-target);
        if (visible<2) return false;
        dst=target;
        start=static_cast<int>(first);
        length=static_cast<int>(visible);
        return true;
      };
      if (!dest || !src || !clip(dstx,srcx,width,dest->getWidth(),src->getWidth()) ||
          !clip(dsty,srcy,height,dest->getHeight(),src->getHeight())) {
        ++task.calls;
        return nullptr;
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_Blit)>) {
    if (task.api=="LICE_Blit") {
      auto& [dest,src,dstx,dsty,srcx,srcy,width,height,alpha,mode]=native;
      if (!dest || !src || alpha==0) {
        ++task.calls;
        return nullptr;
      }
      const auto destination_scale=dest->Extended(LICE_EXT_GET_SCALING,nullptr);
      const auto source_scale=src->Extended(LICE_EXT_GET_SCALING,nullptr);
      if (destination_scale>0 || source_scale>0) {
        const auto [low,high]=std::minmax({dstx,dsty,srcx,srcy});
        if (width<=0 || height<=0) { ++task.calls; return nullptr; }
        if (low< -native_bitmap_extent || high>native_bitmap_extent ||
            std::max(width,height)>native_bitmap_extent)
          invalid("Scaled blit geometry exceeds the supported range");
        const auto physical=mode&LICE_BLIT_IGNORE_SCALING;
        const auto scale_coordinate=[](int value,intptr_t scale) {
          return scale>0 ? int64_t(value)*scale/256 : int64_t(value);
        };
        const auto sw=bitmap_physical_extent(src->getWidth(),source_scale);
        const auto sh=bitmap_physical_extent(src->getHeight(),source_scale);
        const auto dw=bitmap_physical_extent(dest->getWidth(),destination_scale);
        const auto dh=bitmap_physical_extent(dest->getHeight(),destination_scale);
        const int lx=std::max(0,srcx), ly=std::max(0,srcy);
        const int rx=std::min(sw,srcx+width), ry=std::min(sh,srcy+height);
        const int dx=dstx-std::min(0,srcx), dy=dsty-std::min(0,srcy);
        if (rx<=lx || ry<=ly) { ++task.calls; return nullptr; }
        const bool convert_scale=!physical && destination_scale!=source_scale;
        if (convert_scale) check_scaled_blit(dest,src,dx,dy,rx-lx,ry-ly,lx,ly,rx-lx,ry-ly,mode);
        const auto real_scale=[](intptr_t scale){ return scale>0 ? double(scale)/256 : 1.0; };
        const bool uses_integer_path=!convert_scale ||
          (std::abs((rx-lx)*real_scale(source_scale)-scale_coordinate(rx-lx,destination_scale))<.001 &&
           std::abs((ry-ly)*real_scale(source_scale)-scale_coordinate(ry-ly,destination_scale))<.001);
        if (uses_integer_path) {
          const auto safe=[&](int start,int end,int origin,int source_extent,int dest_extent,int flipped_height) {
            const auto dst=scale_coordinate(origin,physical?0:destination_scale);
            const auto first=scale_coordinate(start,physical?0:source_scale)+std::max<int64_t>(0,-dst);
            const auto last=std::min(scale_coordinate(end,physical?0:source_scale),
              first+int64_t(dest_extent)-std::max<int64_t>(0,dst));
            if (last<=first) return true;
            if (flipped_height) return last<=flipped_height && flipped_height-first<=source_extent;
            return last<=source_extent;
          };
          if (!safe(lx,rx,dx,sw,dw,0) || !safe(ly,ry,dy,sh,dh,src->isFlipped()?src->getHeight():0))
            invalid("Scaled integer blit would read outside the native source storage");
        }
      } else {
        const auto clip=[](int& dst,int& start,int& length,int dst_extent,int src_extent) {
          const int64_t shifted_dst=int64_t(dst)-std::min(start,0);
          const int64_t first=std::max(start,0)+std::max<int64_t>(-shifted_dst,0);
          const int64_t last=std::min<int64_t>(src_extent,int64_t(start)+length);
          const int64_t target=std::max<int64_t>(shifted_dst,0);
          const int64_t visible=std::min(last-first,int64_t(dst_extent)-target);
          if (visible<1) return false;
          dst=static_cast<int>(target);
          start=static_cast<int>(first);
          length=static_cast<int>(visible);
          return true;
        };
        if (!clip(dstx,srcx,width,dest->getWidth(),src->getWidth()) ||
            !clip(dsty,srcy,height,dest->getHeight(),src->getHeight())) {
          ++task.calls;
          return nullptr;
        }
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_RotatedBlit)>) {
    if (task.api=="LICE_RotatedBlit") {
      const auto& [dest,src,x,y,w,h,sx,sy,sw,sh,angle,clip,alpha,mode,cx,cy]=native;
      const auto ds=dest->Extended(LICE_EXT_GET_SCALING,nullptr);
      const auto ss=src->Extended(LICE_EXT_GET_SCALING,nullptr);
      if (ds>0 || ss>0 || w<=0 || h<=0 || sw<1 || sh<1) {
        const auto factor=[mode](intptr_t scale){return scale>0 && !(mode&LICE_BLIT_IGNORE_SCALING) ? double(scale)/256 : 1.0;};
        const auto signed_width=std::trunc(w*factor(ds)), signed_height=std::trunc(h*factor(ds));
        const auto width=std::abs(signed_width), height=std::abs(signed_height);
        const auto left=std::trunc(x*factor(ds))+std::min(signed_width,0.0);
        const auto top=std::trunc(y*factor(ds))+std::min(signed_height,0.0);
        const auto columns=std::min(left+width,double(bitmap_physical_extent(dest->getWidth(),ds)))-std::max(left,0.0);
        const auto rows=std::min(top+height,double(bitmap_physical_extent(dest->getHeight(),ds)))-std::max(top,0.0);
        if (columns<=0 || rows<=0) { ++task.calls; return nullptr; }
        const auto step_x=std::abs(sw*factor(ss)/width), step_y=std::abs(sh*factor(ss)/height);
        // Bound the rotated origin and every signed 16.16 increment through clipping and sampling.
        const auto span=(width+height)*.5+std::max(0.0,-left)+std::max(0.0,-top)+columns+rows;
        const auto extent_x=(std::abs(sx)+2*std::abs(sw))*factor(ss)+std::abs(cx)+step_x*span;
        const auto extent_y=(std::abs(sy)+2*std::abs(sh))*factor(ss)+std::abs(cy)+step_y*span;
        if (std::max(extent_x,extent_y)>32760) invalid("Scaled rotation exceeds WDL fixed-point arithmetic");
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_GetPixel)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_PutPixel)>) {
    if (task.api=="LICE_GetPixel" || task.api=="LICE_PutPixel") {
      const auto bitmap=std::get<0>(native);
      const auto x=std::get<1>(native), y=std::get<2>(native);
      auto width=reinterpret_cast<decltype(sdk_LICE__GetWidth)>(task.host.native_function("LICE__GetWidth"));
      auto height=reinterpret_cast<decltype(sdk_LICE__GetHeight)>(task.host.native_function("LICE__GetHeight"));
      int extent_x=bitmap ? width(bitmap) : 0, extent_y=bitmap ? height(bitmap) : 0;
      if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_PutPixel)>) {
        if (bitmap && (std::get<5>(native)&LICE_BLIT_IGNORE_SCALING)) {
          const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
          extent_x=bitmap_physical_extent(extent_x,scale);
          extent_y=bitmap_physical_extent(extent_y,scale);
        }
      }
      if (!bitmap || x<0 || y<0 || x>=extent_x || y>=extent_y) {
        ++task.calls;
        if constexpr (std::is_void_v<R>) return nullptr;
        else return 0u;
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_DrawRect)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_BorderedRect)>) {
    if (task.api=="LICE_DrawRect" || task.api=="LICE_BorderedRect") {
      auto bitmap=std::get<0>(native);
      const int x=std::get<1>(native), y=std::get<2>(native);
      const int width=std::get<3>(native), height=std::get<4>(native);
      const bool bordered=task.api=="LICE_BorderedRect";
      const int limit=bordered ? 512 : 1024;
      const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      const auto mode=std::get<std::tuple_size_v<decltype(native)>-1>(native);
      if (scale>0 && !(mode&LICE_BLIT_IGNORE_SCALING)) {
        if (int64_t(std::max({std::abs(int64_t(x))+std::abs(int64_t(width)),
                             std::abs(int64_t(y))+std::abs(int64_t(height))}))*scale/256>32760)
          invalid("Scaled outline endpoints exceed WDL clipping arithmetic");
        if (x< -limit || x>limit || y< -limit || y>limit ||
            width<1 || width>limit || height<1 || height>limit)
          invalid("Scaled outline geometry exceeds the supported range");
      } else {
        const auto valid_axis=[bordered](int origin,int extent,int bitmap_extent) {
          const int64_t end=int64_t(origin)+extent;
          const auto [low,high]=std::minmax({int64_t(0),int64_t(bitmap_extent),int64_t(origin),end});
          // The bordered variant also computes origin+1 and extent-1 for its fill.
          return end>=INT32_MIN && end<=INT32_MAX && high-low<INT32_MAX &&
            (!bordered || (origin<INT32_MAX && extent>INT32_MIN));
        };
        if (!valid_axis(x,width,bitmap->getWidth()) || !valid_axis(y,height,bitmap->getHeight()))
          invalid("Outline clipping differences must fit in SDK integers");
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_Line)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_LineInt)>) {
    if (task.api=="LICE_Line" || task.api=="LICE_LineInt") {
      const auto& [bitmap,x1,y1,x2,y2,color,alpha,mode,aa]=native;
      const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      if (scale>0 && !(mode&LICE_BLIT_IGNORE_SCALING)) {
        const double extent=std::max({std::abs(double(x1)),std::abs(double(y1)),std::abs(double(x2)),std::abs(double(y2))});
        if (extent*scale/256>32767) invalid("Scaled line endpoints exceed WDL clipping arithmetic");
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_Arc)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_RoundRect)>) {
    if (task.api=="LICE_Arc" || task.api=="LICE_RoundRect") {
      const auto [bitmap,x,y,a,b,c,color,alpha,mode,aa]=native;
      const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      if (scale>0) {
        const bool arc=task.api=="LICE_Arc";
        const double extent=arc ? std::max(std::abs(x),std::abs(y))+a :
          std::max(std::abs(x)+std::abs(a),std::abs(y)+std::abs(b))+2.0;
        const double factor=(mode&LICE_BLIT_IGNORE_SCALING) ? 1 : double(scale)/256;
        const double adjustment=arc || factor==1 ? 0 : std::abs(1.0-1.0/factor);
        if ((extent+adjustment)*factor>8191) invalid("Scaled drawing exceeds WDL rasterizer arithmetic");
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_GradRect)>) {
    if (task.api=="LICE_GradRect") {
      const auto& [bitmap,x,y,w,h,r,g,b,a,dxr,dxg,dxb,dxa,dyr,dyg,dyb,dya,mode]=native;
      const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      if (scale>0) {
        validate_logical_bitmap_rect(bitmap,x,y,w,h,scale);
        const int skip_x=std::max(0,-x), skip_y=std::max(0,-y);
        const int width=std::min(w-skip_x,bitmap->getWidth()-std::max(0,x));
        const int height=std::min(h-skip_y,bitmap->getHeight()-std::max(0,y));
        if (width<=0 || height<=0) { ++task.calls; return nullptr; }
        const auto fixed=[](float value) {
          const double scaled=static_cast<double>(value)*65536.0;
          if (scaled<INT32_MIN || scaled>INT32_MAX) invalid("Gradient coefficient exceeds WDL fixed-point range");
          return static_cast<int64_t>(scaled);
        };
        const auto validate=[&](float start,float horizontal,float vertical,double factor) {
          horizontal=static_cast<float>(horizontal*factor);
          vertical=static_cast<float>(vertical*factor);
          start=static_cast<float>(start*factor);
          start+=skip_x*horizontal;
          start+=skip_y*vertical;
          const auto origin=fixed(start), right=width*fixed(horizontal), bottom=height*fixed(vertical);
          for (const auto corner:{origin+right,origin+bottom,origin+right+bottom})
            if (corner<INT32_MIN || corner>INT32_MAX) invalid("Gradient accumulation exceeds WDL fixed-point range");
        };
        validate(r,dxr,dyr,255);
        validate(g,dxg,dyg,255);
        validate(b,dxb,dyb,255);
        validate(a,dxa,dya,256);
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_DrawChar)>) {
    if (task.api=="LICE_DrawChar") {
      const auto& [bitmap,x,y,c,color,alpha,mode]=native;
      if (x<=-8 || y<=-8) {
        ++task.calls;
        return nullptr;
      }
      if (c>0) validate_logical_bitmap_rect(bitmap,x,y,8,8,bitmap->Extended(LICE_EXT_GET_SCALING,nullptr));
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_DrawText)>) {
    if (task.api=="LICE_DrawText") {
      const auto& [bitmap,x,y,text,color,alpha,mode]=native;
      const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      if (text && scale>0 && scale<256) {
        int64_t column=x, row=y;
        for (const char* p=text;*p;++p) {
          if (*p=='\n') { row+=8; column=x; }
          else if (*p=='\t') column+=40;
          else if (*p!='\r') {
            if (*p>0 && *p!=' ') validate_logical_bitmap_rect(bitmap,column,row,8,8,scale);
            column+=8;
          }
        }
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_Circle)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_DrawCBezier)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_FillCBezier)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_FillTriangle)>) {
    if (task.api=="LICE_Circle" || task.api=="LICE_FillCircle" ||
        task.api=="LICE_DrawCBezier" || task.api=="LICE_FillCBezier" ||
        task.api=="LICE_FillTriangle" || task.api=="LICE_FillTrapezoid") {
      const auto bitmap=std::get<0>(native);
      const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      if (scale>0) {
        // Keep the signed 16.16 edge calculations representable after WDL scales the vertices.
        const auto check_geometry=[&](int mode,auto... coordinates) {
          const auto extent=std::max({std::abs(double(coordinates))...});
          const double factor=(mode&LICE_BLIT_IGNORE_SCALING) ? 1 : double(scale)/256;
          if (extent*factor>8191) invalid("Scaled drawing exceeds WDL rasterizer arithmetic");
        };
        if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_Circle)>) {
          const auto& [dest,x,y,radius,color,alpha,mode,aa]=native;
          check_geometry(mode,std::abs(x)+radius,std::abs(y)+radius);
        } else if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_DrawCBezier)>) {
          const auto& [dest,x1,y1,cx1,cy1,cx2,cy2,x2,y2,color,alpha,mode,aa,tolerance]=native;
          check_geometry(mode,x1,y1,cx1,cy1,cx2,cy2,x2,y2);
        } else if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_FillCBezier)>) {
          const auto& [dest,x1,y1,cx1,cy1,cx2,cy2,x2,y2,yfill,color,alpha,mode,aa,tolerance]=native;
          check_geometry(mode,x1,y1,cx1,cy1,cx2,cy2,x2,y2,yfill);
        } else {
          const auto& [dest,a,b,c,d,e,f,color,alpha,mode]=native;
          check_geometry(mode,a,b,c,d,e,f);
        }
      }
    }
  }

  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE__DrawText)>) {
    if (task.api=="LICE__DrawText") {
      const auto& [font,bitmap,text,count,rect,flags]=native;
      const auto scale=bitmap ? bitmap->Extended(LICE_EXT_GET_SCALING,nullptr) : 0;
      if (scale>0) {
        const auto extent=std::max({std::abs(int64_t(rect->left)),std::abs(int64_t(rect->right)),
          std::abs(int64_t(rect->top)),std::abs(int64_t(rect->bottom))});
        if (extent*scale/256>65536) invalid("Scaled text rectangle exceeds WDL layout arithmetic");
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_CombinePixels)>) {
    if (task.api=="LICE_CombinePixels") {
      const auto source=std::get<1>(native);
      const auto alpha=std::get<2>(native);
      const auto mode=std::get<3>(native);
      if ((mode&LICE_BLIT_MODE_MASK)==LICE_BLIT_MODE_ADD) {
        const double scaled=std::trunc(static_cast<double>(alpha)*256.0);
        const auto fits=[](int64_t value){return value>=INT32_MIN && value<=INT32_MAX;};
        if (scaled<INT32_MIN || scaled>INT32_MAX) invalid("Blend alpha exceeds the SDK fixed-point range");
        int64_t weight=static_cast<int64_t>(scaled);
        if (mode&LICE_BLIT_USE_ALPHA) {
          const auto source_alpha=LICE_GETA(source);
          if (source_alpha) {
            const auto weighted=weight*(source_alpha+1);
            if (!fits(weighted)) invalid("Source alpha exceeds the SDK fixed-point range");
            weight=weighted/256;
          } else weight=0;
        }
        const auto channel=std::max({LICE_GETR(source),LICE_GETG(source),LICE_GETB(source),LICE_GETA(source)});
        if (!fits(weight*channel)) invalid("Additive blend exceeds the SDK fixed-point range");
      } else if (alpha<0 || alpha>1) invalid("Expected blend alpha between zero and one");
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_ClearRect)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_MultiplyAddRect)> ||
                std::is_same_v<decltype(address),decltype(sdk_LICE_FillRect)>) {
    if (task.api=="LICE_ClearRect" || task.api=="LICE_MultiplyAddRect" || task.api=="LICE_FillRect") {
      const auto bitmap=std::get<0>(native);
      const int width=std::get<3>(native), height=std::get<4>(native);
      if (!bitmap || width<=0 || height<=0) {
        ++task.calls;
        return nullptr;
      }
      int64_t scaling=static_cast<int>(bitmap->Extended(LICE_EXT_GET_SCALING,nullptr));
      if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_FillRect)>)
        if (task.api=="LICE_FillRect" && (std::get<7>(native)&LICE_BLIT_IGNORE_SCALING)) scaling=0;
      if (scaling>0 && (width*scaling/256>INT32_MAX || height*scaling/256>INT32_MAX))
        invalid("Scaled rectangle dimensions must fit in SDK integers");
      if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_MultiplyAddRect)>) {
        validate_lice_multiply_add(task,bitmap,scaling,std::get<1>(native),std::get<2>(native),width,height,
          {std::get<5>(native),std::get<6>(native),std::get<7>(native),std::get<8>(native)},
          {std::get<9>(native),std::get<10>(native),std::get<11>(native),std::get<12>(native)});
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_PCM_Source_BuildPeaks)>) {
    if (task.api == "PCM_Source_BuildPeaks") {
      const auto& token=args[0].at("handle").get_ref<const std::string&>();
      const auto it=task.handles.resources.find(token);
      auto owner=it==task.handles.resources.end() ? nullptr : std::get_deleter<OwnedResource>(it->second);
      const int mode=std::get<1>(native);
      if (!owner && it==task.handles.resources.end() && (task.access&native_host_files)) {
        auto& builds=task.handles.borrowed_peak_builds;
        auto active=builds.find(token);
        if ((mode==0)==(active!=builds.end())) invalid("Invalid peak build phase");
        if (mode==0) {
          auto borrowed=std::get<0>(native);
          const auto source_type=[](PCM_source* source) {
            const auto type=source ? source->GetType() : nullptr;
            return std::string_view(type ? type : "");
          };
#ifdef _WIN32
          constexpr size_t maximum_sections=20;
#else
          constexpr size_t maximum_sections=22;
#endif
          std::vector<PCM_source*> sections;
          auto* leaf=borrowed;
          while (source_type(leaf)=="SECTION") {
            if (sections.size()==maximum_sections || std::find(sections.begin(),sections.end(),leaf)!=sections.end())
              invalid("SECTION chain exceeds the peak build depth or contains a cycle");
            sections.push_back(leaf);
            leaf=leaf->GetSource();
          }
          const auto path=leaf ? leaf->GetFileName() : nullptr;
          const std::string format(source_type(leaf));
          if (sections.size()>20 && format!="WAVE" && format!="OPUS" && format!="WAVPACK")
            invalid("SECTION chain exceeds the validated peak build depth for this decoder");
          const bool midi=sections.empty() && format=="MIDI";
          const bool opus=format=="OPUS";
          const bool rex=sections.size()<=1 && format=="REX";
          const auto video_audio_mode=sections.size()<=native_video_section_limit && format=="VIDEO" ? query_video_audio_only(*leaf) : std::nullopt;
          const bool video_audio=video_audio_mode.has_value();
          const bool file_audio=path && *path && (format=="WAVE" || format=="AIFF" || format=="FLAC" ||
            format=="MP3" || format=="OGG" || format=="VORBIS" || format=="WAVPACK" || format=="WV" || opus || rex || video_audio);
          if (midi) {
            const auto entry=task.handles.objects.find(token);
            const auto parent=entry==task.handles.objects.end() ? task.handles.objects.end() :
              task.handles.objects.find(entry->second.parent);
            const auto is_midi=reinterpret_cast<decltype(sdk_TakeIsMIDI)>(task.host.native_function("TakeIsMIDI"));
            if (parent==task.handles.objects.end() || parent->second.type!="MediaItem_Take*" || !is_midi ||
                !is_midi(static_cast<MediaItem_Take*>(task.resolve(Json{{"handle",parent->first}},"MediaItem_Take*"))))
              invalid("Borrowed MIDI peak building requires a project MIDI take source");
          }
          if (!leaf || leaf->GetSource() || (!midi && !file_audio))
            invalid("Borrowed peak building requires a supported file-backed audio decoder or MIDI take source");
          for (auto pending=builds.begin();pending!=builds.end();) {
            task.check();
            try {
              task.resolve(Json{{"handle",pending->first}},"PCM_source*");
              ++pending;
            } catch (const Error& e) {
              if (e.code!="INVALID_HANDLE") throw;
              ++task.calls;
              pending=task.interact([&]{return builds.erase(pending);});
            }
          }
          if (builds.size()>=16) throw Error("HANDLE_LIMIT","Too many active borrowed peak builds");
          const std::string filename(path ? path : "");
          const bool decoder_interaction=sections.size()>8 || rex || video_audio;
          const auto clone=[&]{return borrowed->Duplicate();};
          auto* duplicate=decoder_interaction ? task.interact(clone) : clone();
          if (!duplicate || duplicate==leaf || std::find(sections.begin(),sections.end(),duplicate)!=sections.end())
            invalid("Host did not open an independent audio source");
          std::unique_ptr<PCM_source> copy(duplicate);
          auto* copy_leaf=copy.get();
          if (!sections.empty()) {
            const auto get_section=reinterpret_cast<decltype(sdk_PCM_Source_GetSectionInfo)>(
              task.host.native_function("PCM_Source_GetSectionInfo"));
            const auto read_section=[&](PCM_source* source,auto& shape) {
              auto& [offset,length,reversed]=shape;
              return get_section && get_section(source,&offset,&length,&reversed) &&
                std::isfinite(offset) && std::isfinite(length) && length>0;
            };
            for (auto* original : sections) {
              std::tuple<double,double,bool> original_shape,cloned_shape;
              if (source_type(copy_leaf)!="SECTION" || std::find(sections.begin(),sections.end(),copy_leaf)!=sections.end() ||
                  !read_section(original,original_shape) || !read_section(copy_leaf,cloned_shape) || original_shape!=cloned_shape)
                invalid("Independent SECTION source does not preserve its bounds and reverse state");
              copy_leaf=copy_leaf->GetSource();
            }
          }
          const auto copy_path=copy_leaf ? copy_leaf->GetFileName() : nullptr;
          if (!copy_leaf || filename!=(copy_path ? copy_path : "") || copy_leaf==leaf || copy_leaf->GetSource() ||
              ((midi || opus || rex || video_audio || !sections.empty()) && source_type(copy_leaf)!=format))
            invalid("Independent source does not match the original decoder");
          if (rex && !matching_rex_decoder(*leaf,*copy_leaf))
            invalid("Independent REX source does not match the original decoder");
          if (video_audio && (query_video_audio_only(*copy_leaf)!=video_audio_mode || copy_leaf->GetNumChannels()!=leaf->GetNumChannels() ||
              copy_leaf->GetSampleRate()!=leaf->GetSampleRate()))
            invalid("Independent VIDEO source does not match the original decoder's audio configuration");
          OwnedResource lifetime{};
          lifetime.destroy=[](void* ptr) { delete static_cast<PCM_source*>(ptr); };
          lifetime.peak_build_interaction=decoder_interaction;
          auto managed=std::shared_ptr<void>(copy.release(),std::move(lifetime));
          active=builds.emplace(token,std::move(managed)).first;
        }
        auto& resource=active->second;
        auto lifetime=std::get_deleter<OwnedResource>(resource);
        ++task.calls;
        const auto build=[&]{
          const int status=address(static_cast<PCM_source*>(resource.get()),mode);
          if (mode==0 && status) lifetime->peak_build=address;
          if (mode==2 || (mode==0 && !status)) {
            lifetime->peak_build=nullptr;
            builds.erase(active);
          }
          return status;
        };
        return lifetime->peak_build_interaction ? task.interact(build) : build();
      }
      if (!owner || (!owner->snapshot && !(task.access & native_host_files))) invalid("Expected an authorized media source");
      if ((mode==0) == bool(owner->peak_build)) invalid("Invalid peak build phase");
      ++task.calls;
      int status=std::apply(address,native);
      if (mode==0 && status) owner->peak_build=address;
      if (mode==2) owner->peak_build=nullptr;
      return status;
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_MIDI_DisableSort)>) {
    if (task.api == "MIDI_DisableSort" || task.api == "MIDI_Sort") {
      const auto token=args[0].at("handle").get<std::string>();
      auto& leases=task.handles.deferred_sorts;
      auto take=std::get<0>(native);
      static std::map<std::pair<void*,void*>,NativeHandles*> owners;
      const auto key=std::make_pair(task.project,static_cast<void*>(take));
      auto owner=owners.find(key);
      if (owner!=owners.end() && owner->second!=&task.handles) throw Error("RESOURCE_BUSY","Another document owns this MIDI edit");
      ++task.calls;
      if (task.api == "MIDI_Sort") {
        if (!leases.erase(token)) address(take);
      } else if (!leases.count(token)) {
        if (leases.size()>=16) invalid("Too many unsorted takes");
        auto valid=reinterpret_cast<decltype(sdk_ValidatePtr2)>(task.host.native_function("ValidatePtr2"));
        auto get=reinterpret_cast<decltype(sdk_GetSetMediaItemTakeInfo_String)>(task.host.native_function("GetSetMediaItemTakeInfo_String"));
        auto sort=reinterpret_cast<decltype(sdk_MIDI_Sort)>(task.host.native_function("MIDI_Sort"));
        auto project=static_cast<ReaProject*>(task.project);
        auto expected=task.handles.objects.at(token).identity;
        auto finish=[=](void*) {
          owners.erase(key);
          char guid[64]{};
          if (valid(nullptr,project,"ReaProject*") && valid(project,take,"MediaItem_Take*") &&
              get(take,"GUID",guid,false) && expected==guid) sort(take);
        };
        leases.emplace(token,std::shared_ptr<void>(take,finish));
        owners.emplace(key,&task.handles);
        address(take);
      }
      return nullptr;
    }
  }
  if (meta.contains("undoMode")) {
    if (!task.undo_block) throw Error("UNDO_UNAVAILABLE","Missing host undo manager");
    const bool begin = meta.at("undoMode") == "begin";
    ++task.calls;
    if (begin) task.undo_block(true,"Native API",-1);
    else {
      // The host may serialize project state while finalizing the managed Undo block.
      task.interact([&]{ task.undo_block(false,args.at(args.size()-2).get<std::string>(),args.back().get<int>()); });
    }
    return nullptr;
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_PreventUIRefresh)>) {
    if (task.api == "PreventUIRefresh") {
      const int delta = std::get<0>(native);
      auto& depth=task.handles.ui_refresh_depth;
      if (delta>0 ? depth>INT64_MAX-delta : depth<-int64_t(delta))
        invalid("Unbalanced document UI refresh count");
      ++task.calls;
      task.handles.ui_refresh = address;
      const bool held=depth>0;
      depth+=delta;
      // A single native hold preserves the redraw gate without overflowing the host's shared counter.
      if (!held && depth && !NativeHandles::ui_refresh_documents++) address(1);
      if (held && !depth && !--NativeHandles::ui_refresh_documents) address(-1);
      return nullptr;
    }
  }
  const auto call_host = [&]() -> R {
    const bool project_settings_interaction=task.api=="GetSetProjectInfo_String" &&
      (args[3]==true || ((args[1]=="RENDER_STATS" || args[1]=="RENDER_STATS_SUMMARY") &&
        args[2].is_string() && !args[2].get_ref<const std::string&>().empty()));
    const bool folder_change=task.api=="SetMediaTrackInfo_Value" && args[1]=="I_FOLDERDEPTH";
    if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_CreateBitmap)>) {
      if (bitmap_reservation && std::get<0>(native)!=0 && account_system_bitmap_allocation(task,bitmap_reservation))
        return task.interact([&]{return std::apply(address,native);});
    }
    if (folder_change || project_settings_interaction || meta.value("hostInteraction",false))
      return task.interact([&]{return std::apply(address,native);});
    return std::apply(address,native);
  };
  ++task.calls;
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_SelectProjectInstance)>) {
    if (task.api=="SelectProjectInstance") {
      auto target=std::get<0>(native);
      if (!task.select_project) throw Error("HOST_UNAVAILABLE","Project selection is unavailable");
      task.project_switched=task.select_project(target,[&]{ call_host(); });
      task.check();
      return nullptr;
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_Main_openProject)>) {
    if (task.api=="Main_openProject" && task.select_project) {
      auto extension=fs::u8path(std::get<0>(native)).extension().u8string();
      std::transform(extension.begin(),extension.end(),extension.begin(),
                     [](unsigned char c){return static_cast<char>(std::tolower(c));});
      if (extension!=".rtracktemplate") {
        task.project_switched=task.select_project(nullptr,[&]{ call_host(); });
        task.check();
        return nullptr;
      }
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_Undo_GetEntryTime)>) {
    if (task.api=="Undo_GetEntryTime" && host_786(task)) {
      // REAPER 7.86 exports time_t. Its ReaScript wrapper converts the integer to double.
      using Timestamp=std::time_t (*)(ReaProject*,int);
      auto read_time=reinterpret_cast<Timestamp>(task.host.native_function("Undo_GetEntryTime"));
      return static_cast<double>(std::apply(read_time,native));
    }
  }
  if constexpr (std::is_same_v<decltype(address),decltype(sdk_SetRegionOrMarkerInfo_Value)>) {
    if (task.api=="SetRegionOrMarkerInfo_Value" && host_786(task)) {
      // The 7.86 export returns a native bool. ReaScript exposes it as 0 or 1.
      using SetProperty=bool (*)(ReaProject*,ProjectMarker*,const char*,double);
      auto set=reinterpret_cast<SetProperty>(task.host.native_function("SetRegionOrMarkerInfo_Value"));
      return std::apply(set,native) ? 1.0 : 0.0;
    }
  }
  if constexpr (std::is_same_v<decltype(address), decltype(sdk_SetMediaItemTake_Source)>) {
    if (task.api == "SetMediaItemTake_Source") {
      auto get = reinterpret_cast<decltype(sdk_GetMediaItemTake_Source)>(task.host.native_function("GetMediaItemTake_Source"));
      auto destroy = reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
      auto previous = get(std::get<0>(native));
      const auto token=args[1].is_null() ? std::string{} : args[1].at("handle").get<std::string>();
      auto resource=task.handles.resources.find(token);
      auto owner=resource==task.handles.resources.end() ? nullptr : std::get_deleter<OwnedResource>(resource->second);
      bool exclusive=owner && owner->transferable && resource->second.use_count()==1;
      if (!(task.access & native_host_files)) {
        if (!owner) throw Error("INVALID_HANDLE","Expected a document-owned source");
        const char* previous_type=previous ? previous->GetType() : nullptr;
        if (!exclusive || (previous && (!previous_type || std::strcmp(previous_type,"EMPTY")))) invalid("Transfer requires an exclusive source and an empty take");
      }
      std::unique_ptr<PCM_source,decltype(destroy)> copy(nullptr,destroy);
      if (!exclusive && std::get<1>(native)) {
        if (owner && owner->snapshot) invalid("Open the original media file before attaching it to a project");
        copy.reset(std::get<1>(native)->Duplicate());
        if (!copy) return false;
        std::get<1>(native)=copy.get();
      }
      bool shared_previous=false;
      if (previous && (task.access & native_host_files)) {
        auto project_at=reinterpret_cast<decltype(sdk_EnumProjects)>(task.host.native_function("EnumProjects"));
        auto count_items=reinterpret_cast<decltype(sdk_CountMediaItems)>(task.host.native_function("CountMediaItems"));
        auto item_at=reinterpret_cast<decltype(sdk_GetMediaItem)>(task.host.native_function("GetMediaItem"));
        auto count_takes=reinterpret_cast<decltype(sdk_CountTakes)>(task.host.native_function("CountTakes"));
        auto take_at=reinterpret_cast<decltype(sdk_GetTake)>(task.host.native_function("GetTake"));
        std::set<PCM_source*> visited;
        for (int tab=0; !shared_previous; ++tab) {
          auto proj=project_at(tab,nullptr,0);
          if (!proj) break;
          for (int i=0,n=count_items(proj);i<n && !shared_previous;++i) {
            task.check();
            auto item=item_at(proj,i);
            for (int j=0,k=count_takes(item);j<k && !shared_previous;++j) {
              auto take=take_at(item,j);
              if (!take || take==std::get<0>(native)) continue;
              for (auto src=get(take);src && visited.insert(src).second;src=src->GetSource())
                if (src==previous) {shared_previous=true;break;}
            }
          }
        }
      }
      if (!std::apply(address,native)) return false;
      auto attached=get(std::get<0>(native));
      if (attached && attached==std::get<1>(native)) {
        if (copy) copy.release();
        else {
          owner->transferred=true;
          task.handles.resources.erase(token);
          task.handles.objects.erase(token);
        }
      }
      if (previous && previous!=attached && !shared_previous) destroy(previous);
      task.check();
      return true;
    }
  }
  Json result;
  if constexpr (std::is_void_v<R>) {
    if (meta.contains("destroy")) {
      const auto& token = args.at(0).at("handle").get_ref<const std::string&>();
      const auto object=task.handles.objects.find(token);
      const bool large_bitmap=task.api=="LICE__Destroy" && object!=task.handles.objects.end() &&
        object->second.bitmap_reserved_pixels>4*1024*1024;
      task.handles.objects.erase(token);
      if (large_bitmap) task.interact([&]{ task.handles.resources.erase(token); });
      else task.handles.resources.erase(token);
    }
    else call_host();
  } else if constexpr (std::is_same_v<R, AudioAccessor*> || std::is_same_v<R, LICE_IBitmap*> || std::is_same_v<R, LICE_IFont*> ||
                       std::is_same_v<R, PCM_source*> || std::is_same_v<R, MIDI_eventlist*> ||
                       std::is_same_v<R, joystick_device*> || std::is_same_v<R, IReaperPitchShift*> ||
                       std::is_same_v<R, REAPER_Resample_Interface*> || std::is_same_v<R, midi_Input*> ||
                       std::is_same_v<R, midi_Output*> || std::is_same_v<R, PCM_sink*> ||
                       std::is_same_v<R, REAPER_PeakGet_Interface*> || std::is_same_v<R, REAPER_PeakBuild_Interface*>) {
    if (meta.contains("borrowedFrom")) {
      auto value = std::apply(address, native);
      task.check();
      return borrowed_object(task, value, meta, args);
    }
    if constexpr (std::is_same_v<R,LICE_IBitmap*>) {
      if (meta.contains("reuseBitmap")) {
        const auto& destination=args.at(meta.at("reuseBitmap").get<size_t>());
        if (!destination.is_null()) {
          auto existing=static_cast<R>(task.resolve(destination,"LICE_IBitmap*"));
          ++task.handles.objects.at(destination.at("handle").get_ref<const std::string&>()).revision;
          auto bitmap=std::apply(address,native);
          if (bitmap && bitmap!=existing) {
            releaser<R>(task,meta)(bitmap);
            throw Error("NATIVE_RESULT","SDK returned a different destination bitmap");
          }
          auto& resource=task.handles.objects.at(destination.at("handle").get_ref<const std::string&>());
          const auto pixels=uint64_t(std::max(0,existing->getRowSpan()))*std::max(0,existing->getHeight());
          resource.bitmap_reserved_pixels=std::max(resource.bitmap_reserved_pixels,pixels+pixels/4);
          task.check();
          return bitmap ? destination : Json(nullptr);
        }
      }
    }
    if (task.handles.resources.size() >= 16 || task.handles.objects.size() >= 4096) throw Error("HANDLE_LIMIT", "Document owns 16 SDK resources");
    Release release;
    std::shared_ptr<void> parent;
    const std::string* consumed_source=nullptr;
    std::unique_ptr<PCM_source> peak_source_copy;
    if constexpr (std::is_same_v<R, REAPER_PeakBuild_Interface*>) {
      if (std::get<0>(native) && args[0].contains("copy")) {
        if (!(task.access&native_host_files))
          throw Error("PERMISSION_DENIED","Duplicating a peak source requires host file access");
        auto source=std::get<0>(native);
        const auto type=source->GetType();
        const std::string_view format=type ? type : "";
        if (format!="WAVE" && format!="AIFF" && format!="FLAC" && format!="MP3" && format!="OGG" && format!="VORBIS")
          invalid("Expected a file-backed audio source with a supported decoder");
        const auto path=source->GetFileName();
        if (!path || !*path) invalid("Expected a file-backed audio source");
        const auto original=task.handles.resources.find(args[0].at("copy").at("handle").get_ref<const std::string&>());
        if (original!=task.handles.resources.end()) parent=original->second;
        auto copy=source->Duplicate();
        if (!copy || copy==source) throw Error("NATIVE_RESOURCE","Source did not create an independent peak decoder");
        peak_source_copy.reset(copy);
        std::get<0>(native)=copy;
      } else if (std::get<0>(native)) {
        consumed_source=&args[0].at("handle").get_ref<const std::string&>();
        auto it=task.handles.resources.find(*consumed_source);
        auto owner=it==task.handles.resources.end() ? nullptr : std::get_deleter<OwnedResource>(it->second);
        if (!owner || owner->peak_build || it->second.use_count()!=1)
          invalid("Peak builder requires an idle, unshared document-owned source");
        parent=it->second;
      }
    }
    if constexpr (std::is_same_v<R,midi_Input*> || std::is_same_v<R,midi_Output*>) {
      if constexpr (std::is_same_v<R,midi_Output*>) {
        const auto count=reinterpret_cast<decltype(sdk_GetNumMIDIOutputs)>(task.host.native_function("GetNumMIDIOutputs"));
        const auto device=std::get<0>(native);
        if (device<0 || device>=count()) {
          ++task.calls;
          return nullptr;
        }
        auto& delay=std::get<2>(native);
        if (delay) {
          // Destroy() may return before the driver releases the timing pointer.
          static auto cells=new std::array<int,4096>{};
          static size_t next=0;
          if (next==cells->size()) throw Error("HANDLE_LIMIT","Process MIDI delay storage limit reached");
          (*cells)[next]=*delay;
          delay=&(*cells)[next++];
        }
      }
      release=[](void* ptr){ static_cast<R>(ptr)->Destroy(); };
    }
    else if constexpr (std::is_same_v<R, IReaperPitchShift*> || std::is_same_v<R, REAPER_Resample_Interface*> ||
                       std::is_same_v<R,PCM_sink*> || std::is_same_v<R,REAPER_PeakBuild_Interface*> || std::is_same_v<R,REAPER_PeakGet_Interface*>)
      release = [](void* ptr){ delete static_cast<R>(ptr); };
    else release = releaser<R>(task, meta);
    if constexpr (std::is_same_v<decltype(address),decltype(sdk_PCM_Source_CreateFromSimple)>) slots[0].decoder.release();
    SinkTrackHintDeclaration hint;
    SourceFactoryDeclarations declarations;
    auto raw=[&] {
      if constexpr (std::is_same_v<R, PCM_sink*>) {
        struct Scope {
          SinkTrackHintDeclaration* previous=active_sink_factory;
          ~Scope() { active_sink_factory=previous; }
        } scope;
        active_sink_factory=&hint;
        return call_host();
      } else if constexpr (std::is_same_v<R, PCM_source*>) {
        if (task.api=="PCM_Source_CreateFromType" || task.api=="PCM_Source_CreateFromFile" ||
            task.api=="PCM_Source_CreateFromFileEx") {
          struct Scope {
            SourceFactoryDeclarations* previous=active_source_factory;
            ~Scope() { active_source_factory=previous; }
          } scope;
          active_source_factory=&declarations;
          if (task.api!="PCM_Source_CreateFromType" && args[0].is_string()) {
            const auto& path=args[0].get_ref<const std::string&>();
            const auto n=path.size();
            if (n>=4 && path[n-4]=='.' && (path[n-3]=='r' || path[n-3]=='R') &&
                (path[n-2]=='x' || path[n-2]=='X') && path[n-1]=='2')
              return task.interact(call_host);
          }
          return call_host();
        }
        return call_host();
      } else return call_host();
    }();
    if (raw) {
      OwnedResource deleter{std::move(release),{}};
      if constexpr (std::is_same_v<R, PCM_sink*>) {
        if (hint.sink==raw) deleter.sink_track_hint=hint.contract;
        deleter.sink_low_input_rate=sink_low_input_rate;
        deleter.sink_extended_vorbis=sink_extended_vorbis;
        deleter.sink_mp3_downmix=sink_mp3_downmix;
      }
      if constexpr (std::is_same_v<R, PCM_source*>) {
        deleter.file_source=task.api=="PCM_Source_CreateFromFile" || task.api=="PCM_Source_CreateFromFileEx";
        deleter.source_item_context=declarations.item_context.matches(raw);
        deleter.source_owned_slices=declarations.slices.matches(raw);
        if (declarations.midi_preview.matches(raw)) deleter.source_midi_preview=declarations.midi_preview.contract;
        if constexpr (sizeof...(A)>0) deleter.immutable_decoder=slots[0].immutable_decoder;
      }
      deleter.parent=std::move(parent);
      if constexpr (std::is_same_v<R, PCM_sink*>)
        for (const auto& slot:slots) if (slot.managed_buffer) deleter.parent=slot.managed_buffer;
      if constexpr (std::is_same_v<R, REAPER_PeakBuild_Interface*>) {
        if (peak_source_copy) peak_source_copy.release();
        if (consumed_source) {
          // REAPER's builder destroys the PCM source. Retain only its backing storage.
          std::get_deleter<OwnedResource>(deleter.parent)->transferred=true;
          task.handles.objects.erase(*consumed_source);
          task.handles.resources.erase(*consumed_source);
        } else if (!std::get<0>(native)) {
          deleter.manual_peak_channels=std::get<3>(native);
        }
      }
      if constexpr (std::is_same_v<R,midi_Output*>)
        if (std::get<1>(native)) deleter.midi_stream_delay=std::get<2>(native);
      deleter.transferable=!deleter.source_midi_preview &&
        (task.api=="PCM_Source_CreateFromType" || ((task.access & native_host_files) && task.api.find("PCM_Source_CreateFromFile")==0));
      if constexpr (sizeof...(A)>0) deleter.snapshot = slots[0].snapshot;
      std::shared_ptr<void> owned(raw,std::move(deleter));
      task.check();
      auto token = external_token();
      task.handles.resources.emplace(token, std::move(owned));
      task.handles.objects[token] = {raw, meta.at("returnType"), token};
      if constexpr (std::is_same_v<R,LICE_IBitmap*>) {
        auto& bitmap=task.handles.objects.at(token);
        bitmap.bitmap_reserved_pixels=std::max(bitmap_reservation,
          uint64_t(std::max(0,raw->getRowSpan()))*std::max(0,raw->getHeight()));
        if constexpr (std::is_same_v<decltype(address),decltype(sdk_LICE_CreateBitmap)>)
          if (task.api=="LICE_CreateBitmap") bitmap.system_bitmap=std::get<0>(native)!=0;
      }
      result = {{"handle", token}};
    }
  } else {
    auto value = call_host();
    if constexpr (std::is_same_v<R, bool>) {
      if (resizing_bitmap) {
        const auto bitmap=static_cast<LICE_IBitmap*>(resizing_bitmap->address);
        resizing_bitmap->bitmap_reserved_pixels=bitmap->getBits() ? bitmap_reservation : 0;
      }
      result=value;
    } else if constexpr (std::is_same_v<R, HMENU>) { task.check(); result=borrowed_object(task,value,meta,args); }
    else if constexpr (std::is_same_v<R, const char*>) {
      result = meta.value("returnEncoding","") == "filter-list" ? filter_list(value) : utf8(value);
    } else if constexpr (std::is_same_v<R, char*>) {
      auto free = reinterpret_cast<decltype(sdk_FreeHeapPtr)>(task.host.native_function("FreeHeapPtr"));
      std::shared_ptr<void> owned(value,[free](void* p) { if (p) free(p); });
      result = utf8(value);
      if (value && args[1].is_object()) {
        if (task.handles.resources.size()>=16 || task.handles.objects.size()>=4096) throw Error("HANDLE_LIMIT","Document resource limit reached");
        const auto token=external_token();
        task.handles.objects[token]={value,"SDK heap allocation",token};
        task.handles.resources.emplace(token,std::move(owned));
        result=Json{{"text",std::move(result)},{"allocation",{{"handle",token}}}};
      }
    } else if constexpr (std::is_same_v<R, void*>) {
      if (meta.value("returnEncoding","") == "metronome-source") {
        result=metronome_handle(task,value);
      } else if (meta.value("returnEncoding","") == "config-value") {
        result=config_value(task,meta,args[0].get_ref<const std::string&>(),value,slots[1].number);
      } else if (meta.value("returnEncoding","") == "sdk-function") {
        const auto name = args[0].get<std::string>();
        if (value && value == task.host.native_function(name.c_str()) && task.describe(name)["available"] == true) result=name;
      } else if (meta.value("returnEncoding","")=="property-value") {
        const auto& type=slots.back().property_type;
        if (type=="integer-result") result=static_cast<int>(reinterpret_cast<intptr_t>(value));
        else if (!value) result=nullptr;
        else if (type=="double") result=encode(*static_cast<const double*>(value));
        else if (type=="float") result=encode(*static_cast<const float*>(value));
        else if (type=="int") result=*static_cast<const int*>(value);
        else if (type=="char") result=*static_cast<const signed char*>(value);
        else if (type=="bool") result=*static_cast<const bool*>(value);
        else if (type=="GUID") result=guid_value(task,static_cast<const GUID*>(value));
        else if (type=="text") result=utf8(static_cast<const char*>(value));
        else if (type=="PCM_source") {
          Json source_meta={{"returnType","PCM_source*"},{"borrowedFrom",0}};
          result=borrowed_object(task,value,source_meta,args);
        } else result=task.handle(value,type+"*");
      }
      else if (value) {
        auto bitmap = static_cast<LICE_IBitmap*>(task.resolve(args[0], "LICE_IBitmap*"));
        const auto view=bitmap_pixels(task,bitmap,value);
        if (view.width*view.height>8192) invalid("Bitmap snapshot exceeds its supported extent");
        Json pixels = Json::array();
        for (int y=0; y<view.height; ++y) {
          auto row=view.row(y);
          for (int x=0; x<view.width; ++x) pixels.push_back(row[x]);
        }
        result = {{"width",view.width},{"height",view.height},{"pixels",std::move(pixels)}};
      }
    }
    else if constexpr (std::is_same_v<R, HWND>) {
      task.check();
      result = meta.value("returnEncoding","")=="opened-window" && !args[0].is_object()
        ? Json(value!=nullptr) : window_object(task,value,meta.at("windowRole"),args);
    }
    else if constexpr (std::is_same_v<R, KbdSectionInfo*>) { task.check(); result = borrowed_object(task, value, meta, args); }
    else if constexpr (std::is_same_v<R, GUID*>) result = guid_value(task, value);
    else if constexpr (std::is_pointer_v<R>) {
      task.check();
      if (value && meta.value("sourceProject",false)) {
        if (task.handles.objects.size()>=4096) throw Error("HANDLE_LIMIT","Document handle table is full");
        auto token=external_token();
        task.handles.objects[token]={value,"ReaProject*","source-project",args[0].at("handle").get<std::string>()};
        result={{"handle",token}};
      } else result=task.handle(value,meta.at("returnType"));
    }
    else if constexpr (std::is_same_v<decltype(address),decltype(sdk_GetEnvelopeInfo_Value)>) {
      const auto& param=meta["parameters"][1];
      const auto& key=args[1].get_ref<const std::string&>();
      if (param.contains("handleProperties") && param["handleProperties"].contains(key)) {
        // The SDK returns the numeric address as a double. Validate the exact integer before resolving its identity.
        if (!std::isfinite(value) || value<0 || value>9007199254740991.0 || std::trunc(value)!=value ||
            value>static_cast<double>(std::numeric_limits<uintptr_t>::max()))
          throw Error("NATIVE_RESULT","Invalid envelope property address");
        task.check();
        result=task.handle(reinterpret_cast<void*>(static_cast<uintptr_t>(value)),param["handleProperties"][key]);
      } else result=encode(value);
    }
    else if constexpr (std::is_floating_point_v<R>) result = encode(value);
    else if constexpr (std::is_same_v<R, INT64> || std::is_same_v<R, INT_PTR>) {
      if (meta.value("returnEncoding","") == "theme-color") {
        if (args[0]<0) {
#ifdef _WIN32
          result=theme_font(value,args[1].get<int>());
#else
          result=theme_font(task,args[0].get<int>(),value,args[1].get<int>());
#endif
        } else {
          if (value!=args[1].get<int>() && (value < -1 || value > UINT32_MAX))
            throw Error("NATIVE_RESULT","Unexpected native theme color");
          result=static_cast<int64_t>(value);
        }
      } else result=Json{{"int64",std::to_string(value)}};
    }
    else result = value;
  }
  task.check();
  return outputs(task, params, args, slots.data(), std::move(result));
}

template<class R, class... A>
Json apply(NativeTask& task, const Json& args, const Json& meta, R(*address)(A...)) {
  if (!args.is_array() || args.size() != sizeof...(A)) invalid("Wrong SDK argument count");
  return typed(task, args, meta, address, std::index_sequence_for<A...>{});
}
struct SortField {
  enum class Type { bytes, unsigned_integer, signed_integer, floating_point };
  int offset, width;
  Type type;
  bool big_endian, descending;

  uint64_t bits(const unsigned char* value) const {
    uint64_t result=0;
    for (int i=0;i<width;++i) result=(result<<8)|value[big_endian ? i : width-i-1];
    return result;
  }
  uint64_t key(const unsigned char* value) const {
    const auto raw=bits(value);
    const uint64_t sign=uint64_t{1}<<(width*8-1);
    if (type==Type::signed_integer) return raw^sign;
    if (type!=Type::floating_point) return raw;
    const uint64_t mask=sign|(sign-1);
    const uint64_t magnitude=raw&(sign-1);
    const uint64_t infinity=width==4 ? 0x7f800000ULL : 0x7ff0000000000000ULL;
    if (magnitude>infinity) return mask;
    if (!magnitude) return sign;
    return raw&sign ? raw^mask : raw^sign;
  }
  int compare(const unsigned char* a,const unsigned char* b) const {
    if (descending) std::swap(a,b);
    a+=offset;
    b+=offset;
    if (type==Type::bytes) return std::memcmp(a,b,width);
    const auto left=key(a), right=key(b);
    return (left>right)-(left<right);
  }
};

std::vector<SortField> sort_fields(const Json& descriptor,int record_size) {
  using Type=SortField::Type;
  if (descriptor=="asc" || descriptor=="desc") return {{0,record_size,Type::bytes,false,descriptor=="desc"}};
  if (!descriptor.is_object() || !descriptor.contains("fields")) invalid("Expected 'asc', 'desc' or a field sort descriptor");
  const auto& fields=descriptor.at("fields");
  if (!fields.is_array() || fields.empty() || fields.size()>16) invalid("Expected 1 to 16 sort fields");
  const std::pair<std::string_view,int> types[]={{"u8",1},{"u16",2},{"u32",4},{"u64",8},
    {"i8",1},{"i16",2},{"i32",4},{"i64",8},{"f32",4},{"f64",8}};
  std::vector<SortField> result;
  result.reserve(fields.size());
  for (const auto& field:fields) {
    if (!field.is_object() || !field.contains("offset") || !field.contains("type")) invalid("Expected a sort field offset and type");
    const auto offset=integer(field.at("offset"),0,record_size-1);
    const auto& name=string_arg(field.at("type"));
    const auto order=field.value("order",Json("asc"));
    const auto endian=field.value("endian",Json("little"));
    if ((order!="asc" && order!="desc") || (endian!="little" && endian!="big")) invalid("Invalid sort direction or byte order");
    int width=0;
    Type type=Type::bytes;
    if (name=="bytes") {
      if (!field.contains("width")) invalid("Byte sort fields require a width");
      width=integer(field.at("width"),1,record_size-offset);
    } else {
      const auto match=std::find_if(std::begin(types),std::end(types),[&](const auto& t){return t.first==name;});
      if (match==std::end(types) || match->second>record_size-offset) invalid("Unknown sort type or field outside the record");
      width=match->second;
      if (field.contains("width")) invalid("Numeric sort field width is determined by its type");
      type=name.front()=='i' ? Type::signed_integer : name.front()=='u' ? Type::unsigned_integer : Type::floating_point;
    }
    result.push_back({offset,width,type,endian=="big",order=="desc"});
  }
  return result;
}

struct SortContext {
  const std::vector<SortField>& fields;
  const NativeTask::SortComparator* comparator;
  size_t width;
  std::exception_ptr failure;
};
thread_local SortContext* current_sort=nullptr;
int compare_records(const void* a,const void* b) noexcept {
  auto& sort=*current_sort;
  const auto* left=static_cast<const unsigned char*>(a);
  const auto* right=static_cast<const unsigned char*>(b);
  if (sort.comparator) {
    if (!sort.failure) {
      try { return (*sort.comparator)(left,right,sort.width); }
      catch (...) { sort.failure=std::current_exception(); }
    }
    return 0;
  }
  for (const auto& field:sort.fields) {
    const int order=field.compare(left,right);
    if (order) return order;
  }
  return 0;
}

template<class Fn> Json invoke(NativeTask& task, const Json& args, const Json& meta, void* address) {
  if constexpr (std::is_same_v<Fn,decltype(sdk___mergesort)>) {
    const int extent_limit=args[0].is_array() ? native_buffer_capacity : INT32_MAX;
    const int count=integer(args[1],0,extent_limit), width=integer(args[2],1,extent_limit);
    if (count>extent_limit/width) invalid("Sort record extent exceeds the buffer limit");
    const size_t extent=static_cast<size_t>(count)*width;
    const auto external=args[3].is_object() && args[3].contains("nativeComparator")
      ? static_cast<ReaWeb_NativeComparator*>(published_native_object(task,args[3],REAWEB_NATIVE_COMPARATOR,"nativeComparator"))->compare
      : nullptr;
    const auto fields=task.sort_comparator || external ? std::vector<SortField>{} : sort_fields(args[3],width);
    using BufferRange=std::pair<std::shared_ptr<std::vector<char>>,size_t>;
    const auto range=[&](const Json& value) -> BufferRange {
      if (value.is_object() && value.size()==2 && value.contains("buffer") && value.contains("offset")) {
        const auto offset=static_cast<size_t>(integer(value.at("offset"),0,INT32_MAX));
        return {byte_buffer(task,value.at("buffer"),offset+extent),offset};
      }
      return {byte_buffer(task,value,extent),0};
    };
    const auto [base,base_offset]=args[0].is_array() ? BufferRange{} : range(args[0]);
    const auto [scratch,scratch_offset]=args[4].is_null() ? BufferRange{} : range(args[4]);
    if (base && base==scratch && base_offset<scratch_offset+extent && scratch_offset<base_offset+extent)
      invalid("Sort base and scratch ranges must not overlap");
    Slot slot;
    if (base) slot.buffer.assign(base->begin()+base_offset,base->begin()+base_offset+extent);
    else bytes(args[0],extent,slot);
    task.check();
    ++task.calls;
    std::vector<char> temporary;
    if (count>1) {
      if (scratch) temporary.assign(scratch->begin()+scratch_offset,scratch->begin()+scratch_offset+extent);
      SortContext sort{fields,task.sort_comparator,static_cast<size_t>(width),{}};
      struct SortScope {
        SortContext* previous=current_sort;
        ~SortScope() { current_sort=previous; }
      } scope;
      current_sort=&sort;
      reinterpret_cast<Fn>(address)(slot.buffer.data(),count,width,external ? external : compare_records,scratch ? temporary.data() : nullptr);
      if (sort.failure) std::rethrow_exception(sort.failure);
    }
    Json sorted=base ? args[0] : Json(std::vector<unsigned char>(slot.buffer.begin(),slot.buffer.begin()+extent));
    task.check();
    if (base) std::copy(slot.buffer.begin(),slot.buffer.end(),base->begin()+base_offset);
    if (scratch) std::copy(temporary.begin(),temporary.end(),scratch->begin()+scratch_offset);
    return Json{{"returnValue",nullptr},{"out",{{"base",std::move(sorted)}}}};
  } else return apply(task, args, meta, reinterpret_cast<Fn>(address));
}
#ifdef _WIN32
std::vector<HWND> midi_editor_peers(HWND editor) {
  struct Search {
    HWND current;
    DWORD process;
    std::vector<HWND> peers;
    static BOOL CALLBACK visit(HWND window,LPARAM data) {
      auto& search=*reinterpret_cast<Search*>(data);
      if (search.current!=window) {
        char name[64]{};
        if (GetClassNameA(window,name,sizeof(name)) && !std::strcmp(name,"REAPERmidieditorwnd"))
          search.peers.push_back(window);
      }
      return TRUE;
    }
    static BOOL CALLBACK root(HWND window,LPARAM data) {
      const auto& search=*reinterpret_cast<Search*>(data);
      DWORD process=0;
      GetWindowThreadProcessId(window,&process);
      if (search.process && process==search.process) {
        visit(window,data);
        EnumChildWindows(window,visit,data);
      }
      return TRUE;
    }
  } search{editor,0,{}};
  GetWindowThreadProcessId(editor,&search.process);
  EnumWindows(Search::root,reinterpret_cast<LPARAM>(&search));
  return search.peers;
}
#else
std::vector<HWND> midi_editor_peers(HWND editor) {
  // SWELL window class names can be generic. Match the dialog procedure
  // against the SDK-verified editor in this process.
  const auto dialog=GetWindowLong(editor,DWL_DLGPROC);
  if (!dialog) return {};
  struct Search {
    HWND current;
    LONG_PTR dialog;
    std::vector<HWND> peers;
    static BOOL visit(HWND window,LPARAM data) {
      auto& search=*reinterpret_cast<Search*>(data);
      if (window!=search.current && GetWindowLong(window,DWL_DLGPROC)==search.dialog)
        search.peers.push_back(window);
      return TRUE;
    }
    static BOOL root(HWND window,LPARAM data) {
      visit(window,data);
      EnumChildWindows(window,visit,data);
      return TRUE;
    }
  } search{editor,dialog,{}};
  EnumWindows(Search::root,reinterpret_cast<LPARAM>(&search));
  return search.peers;
}
#endif

Json activate_midi_editor(NativeTask& task,const Json& args) {
  if (args.size()!=2) invalid("Expected a primary MIDI take handle");
  if (!(task.access&16)) throw Error("PERMISSION_DENIED","Activating a MIDI editor requires host UI access");
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
  const auto take=static_cast<MediaItem_Take*>(task.resolve(args[0],"MediaItem_Take*"));
  const auto active=reinterpret_cast<decltype(sdk_MIDIEditor_GetActive)>(task.host.native_function("MIDIEditor_GetActive"));
  const auto editor_take=reinterpret_cast<decltype(sdk_MIDIEditor_GetTake)>(task.host.native_function("MIDIEditor_GetTake"));
  if (!active || !editor_take) throw Error("NATIVE_UNAVAILABLE","MIDI editor verification is unavailable");
  auto previous=active();
  if (previous && editor_take(previous)==take) return true;
  if (!previous) {
#ifdef _WIN32
    const auto main_window=reinterpret_cast<decltype(sdk_GetMainHwnd)>(task.host.native_function("GetMainHwnd"));
    previous=main_window ? main_window() : nullptr;
#else
    return false;
#endif
  }
  HWND target=nullptr;
  for (auto editor:midi_editor_peers(previous)) {
    task.check();
    if (!IsWindow(editor) || editor_take(editor)!=take) continue;
    if (target) throw Error("NATIVE_UNAVAILABLE","Multiple MIDI editors match the take");
    target=editor;
  }
  if (!target) return false;
  const auto dock=reinterpret_cast<decltype(sdk_DockIsChildOfDock)>(task.host.native_function("DockIsChildOfDock"));
  const auto select=reinterpret_cast<decltype(sdk_DockWindowActivate)>(task.host.native_function("DockWindowActivate"));
  if (!dock || !select) throw Error("NATIVE_UNAVAILABLE","MIDI editor dock verification is unavailable");
  bool floating=false;
#ifdef _WIN32
  if (GetWindowThreadProcessId(target,nullptr)!=GetCurrentThreadId()) return false;
  if (dock(target,&floating)>=0) select(target);
  task.check();
  RECT client{};
  if (!IsWindowVisible(target) || !IsWindowEnabled(target) || editor_take(target)!=take ||
      IsIconic(GetAncestor(target,GA_ROOT)) || !GetClientRect(target,&client) || client.right<=0 || client.bottom<=0)
    return false;
  auto receiver=target;
  POINT point{client.right*3/4,client.bottom/2};
  for (;;) {
    const auto child=ChildWindowFromPointEx(receiver,point,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED|CWP_SKIPTRANSPARENT);
    if (!child || child==receiver || GetWindowThreadProcessId(child,nullptr)!=GetCurrentThreadId()) break;
    if (!ClientToScreen(receiver,&point) || !ScreenToClient(child,&point)) return false;
    receiver=child;
  }
  task.interact([&] {
    SendMessageW(receiver,WM_MOUSEACTIVATE,reinterpret_cast<WPARAM>(GetAncestor(receiver,GA_ROOT)),
                 MAKELPARAM(HTCLIENT,WM_LBUTTONDOWN));
  });
#elif defined(__linux__)
  const auto ready=[&] {
    return IsWindow(target) && IsWindowVisible(target) && IsWindowEnabled(target) && editor_take(target)==take;
  };
  if (dock(target,&floating)>=0) task.interact([&] { select(target); });
  task.check();
  if (!ready()) return false;
  task.interact([&] {
    // SWELL keyboard focus alone does not update REAPER's active MIDI editor.
    SendMessage(target,WM_MOUSEACTIVATE,0,0);
    if (ready()) SetFocus(target);
  });
  if (!ready()) return false;
  const auto focused=GetFocus();
  if (focused!=target && (!focused || !IsChild(target,focused))) return false;
#else
  if (dock(target,&floating)>=0) {
    task.interact([&] { select(target); });
  } else {
    if (!IsWindowVisible(target) || !IsWindowEnabled(target)) return false;
    task.interact([&] { SetFocus(target); });
    if (!IsWindow(target)) return false;
    const auto focused=GetFocus();
    if (focused!=target && (!focused || !IsChild(target,focused))) return false;
  }
#endif
  task.check();
  return IsWindow(target) && active()==target && editor_take(target)==take;
#else
  throw Error("NATIVE_UNAVAILABLE","Programmatic MIDI editor activation is unavailable on this platform");
#endif
}

struct ManagedMidiTake {
  ReaProject* project;
  uint64_t generation;
  std::function<uint64_t()> project_generation;
  std::function<void*()> current_project;
  decltype(sdk_ValidatePtr2) validate;
  decltype(sdk_GetSetMediaItemInfo) item_info;
  decltype(sdk_GetSetMediaItemTakeInfo) take_info;
  decltype(sdk_GetMediaItemTake_Item) take_item;
  decltype(sdk_GetMediaItemTake_Source) take_source;
  decltype(sdk_GetMediaItemTrack) item_track;
  decltype(sdk_CountTakes) count_takes;
  decltype(sdk_CountMediaItems) count_items;
  decltype(sdk_GetMediaItem) get_item;
  decltype(sdk_DeleteTrackMediaItem) delete_item;
  MediaItem* item = nullptr;
  MediaItem_Take* take = nullptr;
  PCM_source* source = nullptr;
  GUID item_guid{}, take_guid{};

  static bool matches_guid(const void* live, const GUID& expected) {
    return live && std::memcmp(live,&expected,sizeof(GUID))==0;
  }

  bool project_live() const {
    return (!project_generation || project_generation()==generation ||
        (current_project && current_project()!=project)) && validate(nullptr,project,"ReaProject*");
  }

  bool original_item_live() const {
    return item && project_live() && validate(project,item,"MediaItem*") &&
      matches_guid(item_info(item,"GUID",nullptr),item_guid);
  }

  bool item_present_for_save() const {
    if (!item || !project_live()) return false;
    if (original_item_live()) return true;
    if (!count_items || !get_item) return true;
    // Undo can replace the original pointer while retaining its GUID.
    const int count=count_items(project);
    for (int i=0;i<count;++i) {
      const auto candidate=get_item(project,i);
      if (candidate && matches_guid(item_info(candidate,"GUID",nullptr),item_guid)) return true;
    }
    return false;
  }

  bool owns_item() const {
    if (!original_item_live()) return false;
    if (!take) return count_takes(item)==0;
    return count_takes(item)==1 && validate(project,take,"MediaItem_Take*") && take_item(take)==item &&
      matches_guid(take_info(take,"GUID",nullptr),take_guid) && (!source || take_source(take)==source);
  }

  bool attached() const {
    return owns_item() && source &&
      source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr)==2;
  }

  bool release(bool for_save=false) {
    if (!owns_item()) return for_save ? !item_present_for_save() : !original_item_live();
    if (source && source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr)!=0) {
      source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr);
      if (!owns_item()) return for_save ? !item_present_for_save() : !original_item_live();
      if (source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr)!=0) return false;
    }
    const auto track=item_track(item);
    return track && validate(project,track,"MediaTrack*") && delete_item(track,item) && !original_item_live();
  }
};

// A temporary take can be visible to other documents before its owner releases it.
thread_local std::list<std::weak_ptr<ManagedMidiTake>> temporary_midi_takes;

Json attach_managed_midi(NativeTask& task,const Json& args,bool memory) {
  if (args.size()!=4 && args.size()!=5)
    invalid("Expected a track, MIDI source, primary take and optional position");
  const int permissions=18|(memory ? 0 : native_host_files);
  if ((task.access&permissions)!=permissions)
    throw Error("PERMISSION_DENIED","Attaching a MIDI source requires write and host UI access. File sources also require host file access");
  const double position=args.size()==5 ? finite(args[4]) : 0;
  std::string path;
  double length=0;
  int event_size=0;
  if (memory) {
    const auto& request=args[2];
    if (!request.is_object() || request.size()!=2 || !request.contains("length") || !request.contains("events") ||
        !request.at("events").is_array() || request.at("events").empty() || request.at("events").size()>native_buffer_capacity)
      invalid("Expected a positive length in seconds and up to 64 KiB of packed MIDI events");
    length=finite(request.at("length"));
    if (!(length>0) || !std::isfinite(position+length) || !(position+length>position)) invalid("Invalid MIDI item extent");
    event_size=static_cast<int>(request.at("events").size());
    Slot packed;
    bytes(request.at("events"),event_size,packed);
    validate_packed_midi(packed.buffer.data(),event_size);
  } else {
    path=string_arg(args[2]);
    const auto file_path=fs::u8path(path);
    std::error_code file_error;
    if (!file_path.is_absolute() || !fs::is_regular_file(file_path,file_error))
      invalid("Expected an existing absolute MIDI file path");
  }
  auto* track=static_cast<MediaTrack*>(task.resolve(args[0],"MediaTrack*"));
  auto* primary_take=static_cast<MediaItem_Take*>(task.resolve(args[3],"MediaItem_Take*"));
  auto& attachments=task.handles.midi_attachments;
  if (attachments.size()>=4096 || std::count_if(attachments.begin(),attachments.end(),
      [](const auto& entry){return bool(entry.second);})>=16)
    throw Error("HANDLE_LIMIT","Too many managed MIDI attachments in this document");
  const auto load=[&](auto prototype,const char* name) {
    auto function=reinterpret_cast<decltype(prototype)>(task.host.native_function(name));
    if (!function) throw Error("NATIVE_UNAVAILABLE",std::string("Required SDK function unavailable: ")+name);
    return function;
  };
#define MIDI_SDK(name) load(decltype(sdk_##name){},#name)
  const auto create=memory ? nullptr : MIDI_SDK(PCM_Source_CreateFromFileEx);
  const auto create_midi=memory ? MIDI_SDK(CreateNewMIDIItemInProj) : nullptr;
  const auto get_take=memory ? MIDI_SDK(GetActiveTake) : nullptr;
  const auto destroy=MIDI_SDK(PCM_Source_Destroy);
  const auto add_item=memory ? nullptr : MIDI_SDK(AddMediaItemToTrack);
  const auto add_take=memory ? nullptr : MIDI_SDK(AddTakeToMediaItem);
  const auto set_position=memory ? nullptr : MIDI_SDK(SetMediaItemPosition);
  const auto set_length=memory ? nullptr : MIDI_SDK(SetMediaItemLength);
  const auto update=MIDI_SDK(UpdateItemInProject);
  auto state=std::make_shared<ManagedMidiTake>(ManagedMidiTake{
    static_cast<ReaProject*>(task.project),task.host.project_generation ? task.host.project_generation() : 0,
    task.host.project_generation,task.host.current_project,MIDI_SDK(ValidatePtr2),MIDI_SDK(GetSetMediaItemInfo),
    MIDI_SDK(GetSetMediaItemTakeInfo),MIDI_SDK(GetMediaItemTake_Item),
    MIDI_SDK(GetMediaItemTake_Source),MIDI_SDK(GetMediaItemTrack),MIDI_SDK(CountTakes),
    reinterpret_cast<decltype(sdk_CountMediaItems)>(task.host.native_function("CountMediaItems")),
    reinterpret_cast<decltype(sdk_GetMediaItem)>(task.host.native_function("GetMediaItem")),
    MIDI_SDK(DeleteTrackMediaItem)});
#undef MIDI_SDK
  const auto primary=state->take_source(primary_take);
  if (!primary || !primary->GetType() || std::strcmp(primary->GetType(),"MIDI"))
    invalid("Expected a primary MIDI take");
  std::unique_ptr<PCM_source,decltype(destroy)> file(create ? create(path.c_str(),true) : nullptr,destroy);
  if (create) {
    if (!file || !file->IsAvailable() || !file->GetType() || std::strcmp(file->GetType(),"MIDI") ||
        !file->GetFileName() || !*file->GetFileName()) invalid("REAPER could not open a file-backed MIDI source");
    length=file->GetLength();
    if (!(length>0) || !std::isfinite(length)) invalid("Expected a MIDI file with positive duration");
  }
  task.check();
  const auto attachment=std::make_shared<NativeMidiAttachment>();
  temporary_midi_takes.remove_if([](const auto& entry){return entry.expired();});
  temporary_midi_takes.emplace_back(state);
  attachment->project=task.project;
  attachment->release=[state]{return state->release();};
  attachment->release_for_save=[state]{return state->release(true);};
  attachment->attached=[state]{return state->attached();};
  const auto token=external_token();
  Json result{{"handle",token}};
  attachments.emplace(token,attachment);
  try {
    state->item=memory ? create_midi(track,position,position+length,nullptr) : add_item(track);
    if (!state->item) throw Error("NATIVE_UNAVAILABLE","REAPER did not create the temporary item");
    const auto require_guid=[&](void* value) {
      if (value) return *static_cast<const GUID*>(value);
      if (state->delete_item(track,state->item)) state->item=nullptr;
      throw Error("NATIVE_UNAVAILABLE","REAPER did not identify the temporary item or take");
    };
    state->item_guid=require_guid(state->item_info(state->item,"GUID",nullptr));
    state->take=memory ? get_take(state->item) : add_take(state->item);
    if (!state->take) throw Error("NATIVE_UNAVAILABLE","REAPER did not create the temporary take");
    state->take_guid=require_guid(state->take_info(state->take,"GUID",nullptr));
    const auto temp_take=task.handle(state->take,"MediaItem_Take*");
    auto* previous=state->take_source(state->take);
    if (memory) {
      if (!previous || !previous->GetType() || std::strcmp(previous->GetType(),"MIDI") ||
          (previous->GetFileName() && *previous->GetFileName()) ||
          task.call("MIDI_SetAllEvts",Json::array({temp_take,args[2].at("events"),event_size}),false)!=true)
        throw Error("NATIVE_UNAVAILABLE","REAPER did not populate the temporary in-memory MIDI take");
      state->source=state->take_source(state->take);
    } else {
      if (previous && (!previous->GetType() || std::strcmp(previous->GetType(),"EMPTY")))
        throw Error("NATIVE_UNAVAILABLE","REAPER did not create an empty temporary take");
      state->take_info(state->take,"P_SOURCE",file.get());
      if (state->take_source(state->take)!=file.get())
        throw Error("NATIVE_UNAVAILABLE","REAPER did not transfer MIDI file ownership to the take");
      state->source=file.release();
      if (previous) destroy(previous);
      if (!set_position(state->item,position,false) || !set_length(state->item,length,false))
        throw Error("NATIVE_UNAVAILABLE","REAPER did not size the temporary item");
    }
    update(state->item);
    task.check();
    if (!state->validate(state->project,primary_take,"MediaItem_Take*") || state->take_source(primary_take)!=primary)
      throw Error("NATIVE_UNAVAILABLE","The primary MIDI take changed");
    const auto primary_handle=task.call("GetMediaItemTake_Source",Json::array({args[3]}),false);
    const auto secondary=task.call("GetMediaItemTake_Source",Json::array({temp_take}),false);
    const auto response=task.call("method",Json::array({secondary,"Extended",PCM_SOURCE_EXT_SETASSECONDARYSOURCE,
      primary_handle,Json{{"move",true}}}),false);
    if (response.at("returnValue")!=1 || !state->attached())
      throw Error("NATIVE_UNAVAILABLE","REAPER did not attach the temporary MIDI take");
    task.check();
    return result;
  } catch (...) {
    if (attachment->release()) attachments.erase(token);
    else if (task.defer_midi_cleanup) {
      task.defer_midi_cleanup(attachment);
      attachments.erase(token);
    }
    throw;
  }
}

using MidiPoolMembers=std::vector<std::pair<MediaItem_Take*,MediaItem*>>;

MidiPoolMembers midi_pool_members(NativeTask& task,PCM_source* source,MediaItem_Take* take,bool allow,
                                 std::string* pool_id=nullptr) {
  GUID pool{};
  int members=0;
  MediaItem_Take* first=nullptr;
  const int status=source->Extended(PCM_SOURCE_EXT_GETPOOLEDMIDIID2,&pool,&members,allow ? &first : nullptr);
  const auto type=source->GetType();
  const bool pooled=(type && !std::strcmp(type,"MIDIPOOL")) || members>1;
  if (pooled && !allow) throw Error("RESOURCE_BUSY","A pooled MIDI source requires explicit opt-in");
  if (pool_id) *pool_id=pooled && status>0 ? std::string(reinterpret_cast<const char*>(&pool),sizeof(pool)) : "";
  if (members<=1) return {};
#define MIDI_POOL_SDK(name) reinterpret_cast<decltype(sdk_##name)>(task.host.native_function(#name))
  const auto validate=MIDI_POOL_SDK(ValidatePtr2);
  const auto get_source=MIDI_POOL_SDK(GetMediaItemTake_Source);
  const auto count_items=MIDI_POOL_SDK(CountMediaItems);
  const auto item_at=MIDI_POOL_SDK(GetMediaItem);
  const auto count_takes=MIDI_POOL_SDK(CountTakes);
  const auto take_at=MIDI_POOL_SDK(GetTake);
#undef MIDI_POOL_SDK
  auto* project=static_cast<ReaProject*>(task.project);
  if (status<=0 || !first || !validate || !validate(project,first,"MediaItem_Take*"))
    throw Error("INVALID_HANDLE","The host did not verify the shared MIDI pool in this project");
  if (!get_source || !count_items || !item_at || !count_takes || !take_at)
    throw Error("NATIVE_UNAVAILABLE","The host cannot enumerate all shared MIDI takes");
  MidiPoolMembers result;
  for (int i=0,n=count_items(project);i<n;++i) {
    task.check();
    auto* item=item_at(project,i);
    for (int j=0,k=count_takes(item);j<k;++j) {
      auto* member=take_at(item,j);
      auto* candidate=member ? get_source(member) : nullptr;
      GUID id{};
      if (candidate && candidate->Extended(PCM_SOURCE_EXT_GETPOOLEDMIDIID2,&id,nullptr,nullptr)>0 &&
          !std::memcmp(&pool,&id,sizeof(id))) result.emplace_back(member,item);
    }
  }
  if (result.size()!=static_cast<std::size_t>(members) ||
      std::none_of(result.begin(),result.end(),[&](const auto& member) { return member.first==take; }))
    throw Error("INVALID_HANDLE","The host did not enumerate all MIDI pool members in this project");
  return result;
}

struct MidiWriteBaseline {
  double position, length, rate, offset, loop;
  std::string hash;
  bool matches(const MidiWriteBaseline& other) const {
    return std::tie(position,length,rate,offset,loop,hash)==
      std::tie(other.position,other.length,other.rate,other.offset,other.loop,other.hash);
  }
};

MidiWriteBaseline midi_write_baseline(NativeTask& task,MediaItem_Take* take) {
  const auto item_of=reinterpret_cast<decltype(sdk_GetMediaItemTake_Item)>(task.host.native_function("GetMediaItemTake_Item"));
  const auto item_value=reinterpret_cast<decltype(sdk_GetMediaItemInfo_Value)>(task.host.native_function("GetMediaItemInfo_Value"));
  const auto take_value=reinterpret_cast<decltype(sdk_GetMediaItemTakeInfo_Value)>(task.host.native_function("GetMediaItemTakeInfo_Value"));
  const auto hash=reinterpret_cast<decltype(sdk_MIDI_GetHash)>(task.host.native_function("MIDI_GetHash"));
  auto* item=item_of ? item_of(take) : nullptr;
  std::array<char,128> value{};
  if (!item || !item_value || !take_value || !hash || !hash(take,false,value.data(),static_cast<int>(value.size())) ||
      !value.front() || value.back()) throw Error("NATIVE_UNAVAILABLE","The MIDI take's timing and event baseline is unavailable");
  return {item_value(item,"D_POSITION"),item_value(item,"D_LENGTH"),take_value(take,"D_PLAYRATE"),
    take_value(take,"D_STARTOFFS"),item_value(item,"B_LOOPSRC"),value.data()};
}

struct MidiCurvePreparation;

struct MidiWriteSession {
  static constexpr std::size_t event_limit=4096;
  using Active=std::array<unsigned int,48*4>;
  struct Block {
    double time;
    int frames;
    Active active;
    std::vector<MIDI_event_t> events;
    double cycle_time{};
    unsigned segment{};
    std::vector<int> cc_cuts;
    std::vector<Block> cc_ranges;
    double source_begin=-1,source_end=-1;
    std::vector<std::pair<int,int>> generated_note_ticks;
  };
  Json source;
  void* project;
  MediaItem_Take* take;
  int rate,mode;
  double start,time;
  MidiWriteBaseline baseline;
  bool pooled=false;
  bool single_cycle=false;
  bool split_cycles=false;
  bool subframe_cycles=false;
  bool retrigger_cycle_notes=false;
  bool hold_cycle_notes=false;
  bool last_cycle_write_wins=false;
  bool restore_cc_boundaries=false;
  bool interpolate_cc_pairs=false;
  bool interpolate_cc_cycles=false;
  bool editable_cc_boundaries=false;
  bool editable_cc_cross_cycle=false;
  bool editable_cc_seam=false;
  bool editable_cc_seam_reset=false;
  bool editable_cc_seam_tail=false;
  int cc_fit_anchors=48;
  int cc_verification_seconds=128;
  int cc_tolerance_value=-1;
  double cc_tolerance_ticks=0;
  std::string pool_id;
  MidiPoolMembers members;
  Active active{};
  std::vector<Block> blocks;
  std::size_t events=0;
  std::size_t input_blocks=0;
  unsigned segment=0;
  bool closed=false;
  std::shared_ptr<MidiCurvePreparation> preparation;

  bool contains(double position) const {
    return position>=baseline.position && position<baseline.position+baseline.length;
  }

  std::size_t seal() {
    if (blocks.empty()) return 0;
    auto& block=blocks.back();
    std::vector<MIDI_event_t> ending;
    for (int channel=0;channel<16;++channel) for (int note=0;note<128;++note) {
      if (!(active[channel*4+note/32] & (1u<<(note%32)))) continue;
      MIDI_event_t event{};
      event.frame_offset=block.frames-1;
      event.size=3;
      event.midi_message[0]=static_cast<unsigned char>(0x80|channel);
      event.midi_message[1]=static_cast<unsigned char>(note);
      ending.push_back(event);
    }
    if (events+ending.size()>event_limit) throw Error("HANDLE_LIMIT","MIDI write session event limit reached");
    block.events.insert(block.events.end(),ending.begin(),ending.end());
    events+=ending.size();
    active.fill(0);
    return ending.size();
  }

  Json write(NativeTask& task,const Json& handle,int frames) {
    auto* input=static_cast<MIDI_eventlist*>(task.resolve(handle,"MIDI_eventlist*"));
    if (!task.handles.resources.count(handle.at("handle").get<std::string>()))
      invalid("Expected an owned MIDI event list");
    const auto size=input->GetSize();
    if (size<0 || size>native_bulk_buffer_capacity || input_blocks>=event_limit)
      throw Error("HANDLE_LIMIT","MIDI write session block limit reached");
    Block block{time,frames,active,{}};
    block.segment=segment;
    auto next=active;
    for (int cursor=0,frame=0;cursor<size;) {
      const auto prior=cursor;
      const auto* event=input->EnumItems(&cursor);
      if (!event || cursor<=prior || cursor>size || event->size!=3 ||
          cursor-prior<static_cast<int>(offsetof(MIDI_event_t,midi_message))+3 ||
          event->frame_offset<frame || event->frame_offset>=frames ||
          event->midi_message[1]>=128 || event->midi_message[2]>=128)
        invalid("Expected ordered three-byte MIDI events within the block");
      if (events+block.events.size()>=event_limit) throw Error("HANDLE_LIMIT","MIDI write session event limit reached");
      frame=event->frame_offset;
      const int channel=event->midi_message[0]&15, key=event->midi_message[1];
      const auto bit=1u<<(key%32);
      if (event->is_note()) {
        auto& word=next[channel*4+key/32];
        const bool on=event->is_note_on();
        if (static_cast<bool>(word&bit)==on || (on && frame==frames-1))
          invalid("Expected distinct MIDI note pairs and room to end held notes");
        if (on) word|=bit;
        else word&=~bit;
      } else if (!hold_cycle_notes && (!subframe_cycles || editable_cc_boundaries) &&
                 (event->midi_message[0]&0xf0)==0xb0 && key<120) {
        next[(16+channel)*4+key/32]|=bit;
      } else invalid(hold_cycle_notes || subframe_cycles ? "This cycle mode accepts only note events" :
                     "MIDI write sessions accept notes and continuous controllers");
      MIDI_event_t copy{};
      copy.frame_offset=event->frame_offset;
      copy.size=3;
      std::copy_n(event->midi_message,3,copy.midi_message);
      block.events.push_back(copy);
    }
    const double end=time+static_cast<double>(frames)/rate;
    if (end<=time || end>baseline.position+baseline.length+1e-9) invalid("MIDI write block is outside the take");
    const auto count=block.events.size();
    if (blocks.size()>=64) {
      const auto lanes=[](const Block& part) {
        std::set<int> keys;
        for (const auto& event:part.events) {
          if ((event.midi_message[0]&0xf0)!=0xb0) return std::set<int>{};
          keys.insert((event.midi_message[0]&15)*128+event.midi_message[1]);
        }
        return keys;
      };
      const auto ppq=reinterpret_cast<decltype(sdk_MIDI_GetPPQPosFromProjTime)>(task.host.native_function("MIDI_GetPPQPosFromProjTime"));
      const auto compact=[&](Block& previous,Block& following) {
        if (!editable_cc_boundaries || !ppq) return false;
        const auto& tail=previous.cc_ranges.empty() ? previous : previous.cc_ranges.back();
        const auto tail_end=tail.time+static_cast<double>(tail.frames)/rate;
        const bool gap=following.time>tail_end+1e-9;
        const bool adjacent=std::abs(following.time-tail_end)<=1e-9 && tail.segment==following.segment;
        if (!gap && !adjacent && !last_cycle_write_wins) return false;
        const auto before=lanes(tail),after=lanes(following);
        if (before.empty() || after.empty()) return false;
        if (!adjacent || !previous.cc_ranges.empty() || !following.cc_ranges.empty()) {
          const auto needed=previous.cc_ranges.size()+1+following.cc_ranges.size();
          if (needed>previous.cc_ranges.capacity())
            previous.cc_ranges.reserve(std::max(needed,previous.cc_ranges.capacity()*2));
          auto ranges=std::move(following.cc_ranges);
          previous.cc_ranges.push_back(std::move(following));
          for (auto& range:ranges) previous.cc_ranges.push_back(std::move(range));
          return true;
        }
        if (previous.frames>native_bulk_buffer_capacity-following.frames) return false;
        const auto offset=previous.frames;
        const double seam=ppq(take,following.time);
        const double last=ppq(take,previous.time+static_cast<double>(previous.events.back().frame_offset)/rate);
        if (!std::isfinite(seam) || !std::isfinite(last) || last>=seam) return false;
        const bool fractional=std::abs(seam-std::round(seam))>1e-7;
        if (!fractional && std::round(last)>=seam) return false;
        previous.events.reserve(previous.events.size()+following.events.size());
        const bool keep_boundary=fractional || before!=after || !previous.cc_cuts.empty() || !following.cc_cuts.empty();
        if (keep_boundary) {
          previous.cc_cuts.reserve(previous.cc_cuts.size()+following.cc_cuts.size()+1);
          previous.cc_cuts.push_back(previous.frames);
          for (const auto cut:following.cc_cuts) previous.cc_cuts.push_back(offset+cut);
        }
        for (auto event:following.events) {
          event.frame_offset+=offset;
          previous.events.push_back(event);
        }
        previous.frames=offset+following.frames;
        previous.segment=following.segment;
        return true;
      };
      if (!compact(blocks.back(),block)) {
        auto next=std::next(blocks.begin());
        for (;next!=blocks.end();++next) if (compact(*std::prev(next),*next)) break;
        if (next==blocks.end()) throw Error("HANDLE_LIMIT","MIDI write session block limit reached without a compactable CC boundary");
        blocks.erase(next);
        blocks.push_back(std::move(block));
      }
    } else blocks.push_back(std::move(block));
    ++input_blocks;
    events+=count;
    active=next;
    time=end;
    return Json{{"events",count},{"nextTime",time}};
  }
};

std::vector<MidiWriteSession::Block> align_midi_write_blocks(NativeTask& task,const MidiWriteSession& session) {
  const auto count=reinterpret_cast<decltype(sdk_CountTempoTimeSigMarkers)>(task.host.native_function("CountTempoTimeSigMarkers"));
  const auto get=reinterpret_cast<decltype(sdk_GetTempoTimeSigMarker)>(task.host.native_function("GetTempoTimeSigMarker"));
  const auto to_ppq=reinterpret_cast<decltype(sdk_MIDI_GetPPQPosFromProjTime)>(task.host.native_function("MIDI_GetPPQPosFromProjTime"));
  if (!count || !get || !to_ppq) throw Error("NATIVE_UNAVAILABLE","Host tempo map is unavailable");
  auto* project=static_cast<ReaProject*>(task.project);
  std::vector<std::pair<double,bool>> points;
  for (int index=0,n=count(project);index<n;++index) {
    task.check();
    double time=0,beat=0,bpm=0;
    int measure=0,numerator=0,denominator=0;
    bool ramp=false;
    if (!get(project,index,&time,&measure,&beat,&bpm,&numerator,&denominator,&ramp) || !std::isfinite(time) ||
        (!points.empty() && time<=points.back().first))
      throw Error("NATIVE_UNAVAILABLE","The host tempo markers are invalid or unordered");
    points.emplace_back(time,ramp);
  }
  std::vector<MidiWriteSession::Block> blocks;
  for (const auto& block:session.blocks) {
    task.check();
    const auto end=block.time+static_cast<double>(block.frames)/session.rate;
    const auto ppq_first=to_ppq(session.take,block.time), ppq_last=to_ppq(session.take,end);
    if (!(ppq_first>=0 && ppq_last>ppq_first && ppq_last<=INT32_MAX))
      throw Error("INVALID_ARGUMENT","MIDI write block is outside the supported source tick range");
    auto marker=std::upper_bound(points.begin(),points.end(),block.time,
      [](double position,const auto& point) { return position<point.first; });
    auto active=block.active;
    auto next=block.events.begin();
    int first=0;
    while (first<block.frames) {
      const bool splits=marker!=points.end() && marker->first<end;
      const int boundary=splits ? static_cast<int>(std::lround((marker->first-block.time)*session.rate)) : block.frames;
      if (boundary<=first || (splits && boundary>=block.frames))
        throw Error("NATIVE_UNAVAILABLE","Tempo marker cannot be aligned to a MIDI write frame");
      int limit=boundary;
      if (marker!=points.begin() && marker!=points.end() && std::prev(marker)->second) {
        limit=std::min(boundary,first+std::max(1,session.rate/100));
        const auto tick=[&](double frame) { return to_ppq(session.take,block.time+frame/session.rate); };
        const auto left=tick(first);
        for (;;) {
          const auto middle=tick((first+limit)*.5), right=tick(limit);
          if (!(left<middle && middle<right))
            throw Error("NATIVE_UNAVAILABLE","Tempo transition cannot be aligned to MIDI source ticks");
          if (std::abs(middle-(left+right)*.5)<=.125) break;
          if (limit-first==1) throw Error("NATIVE_UNAVAILABLE","Tempo transition exceeds MIDI timing precision");
          limit=first+(limit-first)/2;
        }
      }
      MidiWriteSession::Block part{block.time+static_cast<double>(first)/session.rate,limit-first,active,{},block.cycle_time};
      while (next!=block.events.end() && next->frame_offset<limit) {
        auto event=*next++;
        event.frame_offset-=first;
        part.events.push_back(event);
        const int channel=event.midi_message[0]&15,key=event.midi_message[1];
        const auto bit=1u<<(key%32);
        if (event.is_note()) {
          auto& word=active[channel*4+key/32];
          if (event.is_note_on()) word|=bit;
          else word&=~bit;
        } else active[(16+channel)*4+key/32]|=bit;
      }
      if (blocks.size()>=128) throw Error("HANDLE_LIMIT","Too many blocks after splitting the tempo map");
      blocks.push_back(std::move(part));
      first=limit;
      if (splits && limit==boundary) ++marker;
    }
  }
  return blocks;
}

void require_midi_write_stopped(NativeTask& task) {
  const auto play=reinterpret_cast<decltype(sdk_GetPlayStateEx)>(task.host.native_function("GetPlayStateEx"));
  if (!play) throw Error("NATIVE_UNAVAILABLE","Host transport state is unavailable");
  if (play(static_cast<ReaProject*>(task.project))!=0)
    throw Error("RESOURCE_BUSY","MIDI write sessions require a stopped project");
}

template<class Prepare>
void transact_raw_midi(NativeTask& task,MediaItem_Take* take,MidiPoolMembers members,const char* undo_name,
                       Prepare prepare,bool* closed=nullptr) {
#define MIDI_RAW_SDK(name) reinterpret_cast<decltype(sdk_##name)>(task.host.native_function(#name))
  const auto get=MIDI_RAW_SDK(MIDI_GetAllEvts);
  const auto set=MIDI_RAW_SDK(MIDI_SetAllEvts);
  const auto item_of=MIDI_RAW_SDK(GetMediaItemTake_Item);
  const auto update=MIDI_RAW_SDK(UpdateItemInProject);
  const auto mark=MIDI_RAW_SDK(MarkProjectDirty);
  const auto begin=MIDI_RAW_SDK(Undo_BeginBlock2);
  const auto end=MIDI_RAW_SDK(Undo_EndBlock2);
#undef MIDI_RAW_SDK
  if (!get || !set || !item_of || !update || !mark || !begin || !end)
    throw Error("NATIVE_UNAVAILABLE","Host raw MIDI transaction functions are unavailable");
  std::vector<char> before(native_bulk_buffer_capacity), after(native_bulk_buffer_capacity);
  int before_size=static_cast<int>(before.size());
  auto* item=item_of(take);
  if (!item || !get(take,before.data(),&before_size) || before_size<0 || before_size>static_cast<int>(before.size()))
    throw Error("NATIVE_RESULT","Could not snapshot the MIDI source before writing");
  if (members.empty()) members.emplace_back(take,item);
  const auto matches=[&](const char* expected,int expected_size) {
    return std::all_of(members.begin(),members.end(),[&](const auto& member) {
      int actual_size=static_cast<int>(after.size());
      return get(member.first,after.data(),&actual_size) && actual_size==expected_size &&
        (!actual_size || std::memcmp(after.data(),expected,actual_size)==0);
    });
  };
  if (!matches(before.data(),before_size))
    throw Error("NATIVE_RESULT","Pool members did not expose an identical raw MIDI source");
  const auto packed=prepare(std::string_view(before.data(),before_size));
  const auto size=static_cast<int>(packed.size());
  auto* project=static_cast<ReaProject*>(task.project);
  task.check();
  task.interact([&] {
    if (closed) *closed=true;
    begin(project);
    const bool accepted=set(take,packed.data(),size) && matches(packed.data(),size);
    const bool recovered=accepted || (set(take,before.data(),before_size) && matches(before.data(),before_size));
    for (const auto& member:members) update(member.second);
    if (accepted || !recovered) mark(project);
    end(project,undo_name,accepted || !recovered ? -1 : 0);
    if (!accepted) throw Error("NATIVE_RESULT",recovered ? "REAPER changed or rejected the raw MIDI stream and the source was restored" :
      "REAPER changed or rejected the raw MIDI stream and could not restore the source");
  });
}

Json write_raw_midi(NativeTask& task,const Json& args,MediaItem_Take* take,PCM_source* source) {
  require_midi_write_stopped(task);
  if ((args.size()!=4 && args.size()!=5) || (!args[2].is_array() && !args[2].is_object()) ||
      (args.size()==5 && (!args[4].is_object() || args[4].size()!=1 || !args[4].contains("pooled") ||
                        !args[4].at("pooled").is_boolean())))
    invalid("Expected packed MIDI events, a byte count and optional pool settings");
  const auto path=source->GetFileName();
  if (path && *path) throw Error("NATIVE_UNAVAILABLE","Raw MIDI writing requires an in-project source");
  auto members=midi_pool_members(task,source,take,args.size()==5 && args[4].at("pooled").get<bool>());
  const auto size=integer(args[3],9,args[2].is_object() ? native_bulk_buffer_capacity : native_buffer_capacity);
  Slot slot;
  const auto owned=args[2].is_object() ? byte_buffer(task,args[2],size) : nullptr;
  if (!owned) bytes(args[2],size,slot);
  const char* input=owned ? owned->data() : slot.buffer.data();
  std::int64_t position=0;
  for (int offset=0;offset<size;) {
    task.check();
    if (size-offset<9) invalid("Incomplete packed MIDI event header");
    std::int32_t delta=0;
    std::uint32_t length=0;
    std::memcpy(&delta,input+offset,sizeof(delta));
    std::memcpy(&length,input+offset+5,sizeof(length));
    offset+=9;
    position+=delta;
    if (position<0 || position>INT32_MAX || length>static_cast<unsigned>(size-offset) ||
        (length && static_cast<unsigned char>(input[offset])<0x80))
      invalid("Invalid packed MIDI event or source tick");
    offset+=static_cast<int>(length);
  }
  transact_raw_midi(task,take,std::move(members),"Native raw MIDI write",
    [&](std::string_view) { return std::string_view(input,size); });
  return true;
}

Json convert_midi_to_in_project(NativeTask& task,MediaItem_Take* take,PCM_source* source) {
  require_midi_write_stopped(task);
  if ((task.access&18)!=18)
    throw Error("PERMISSION_DENIED","Converting MIDI requires write and host UI access");
  const auto path=source->GetFileName();
  if (!path || !*path) invalid("Expected a file-backed MIDI take source");
#define MIDI_EMBED_SDK(name) reinterpret_cast<decltype(sdk_##name)>(task.host.native_function(#name))
  const auto item_of=MIDI_EMBED_SDK(GetMediaItemTake_Item);
  const auto active=MIDI_EMBED_SDK(GetActiveTake);
  const auto get=MIDI_EMBED_SDK(GetMediaItemTake_Source);
  const auto count=MIDI_EMBED_SDK(CountSelectedMediaItems);
  const auto at=MIDI_EMBED_SDK(GetSelectedMediaItem);
  const auto select_all=MIDI_EMBED_SDK(SelectAllMediaItems);
  const auto select=MIDI_EMBED_SDK(SetMediaItemSelected);
  const auto command=MIDI_EMBED_SDK(Main_OnCommandEx);
  const auto text=MIDI_EMBED_SDK(kbd_getTextFromCmd);
  const auto section=MIDI_EMBED_SDK(SectionFromUniqueID);
  const auto validate=MIDI_EMBED_SDK(ValidatePtr2);
  const auto begin=MIDI_EMBED_SDK(Undo_BeginBlock2);
  const auto end=MIDI_EMBED_SDK(Undo_EndBlock2);
#undef MIDI_EMBED_SDK
  constexpr int convert_to_in_project=40684;
  const auto name=(text && section) ? text(convert_to_in_project,section(0)) : nullptr;
  if (!item_of || !active || !get || !count || !at || !select_all || !select || !command ||
      !validate || !begin || !end || !name || !*name)
    throw Error("NATIVE_UNAVAILABLE","Host MIDI source conversion is unavailable");
  auto* project=static_cast<ReaProject*>(task.project);
  auto* item=item_of(take);
  if (!item || active(item)!=take || get(take)!=source)
    throw Error("INVALID_HANDLE","MIDI conversion requires the item's active take");
  std::vector<MediaItem*> selection;
  for (int index=0,n=count(project);index<n;++index) {
    task.check();
    if (auto* selected=at(project,index)) selection.push_back(selected);
  }
  bool embedded=false;
  task.interact([&] {
    begin(project);
    select_all(project,false);
    select(item,true);
    command(convert_to_in_project,0,project);
    select_all(project,false);
    for (auto* selected:selection) if (validate(project,selected,"MediaItem*")) select(selected,true);
    if (validate(project,take,"MediaItem_Take*")) {
      auto* actual=get(take);
      const auto filename=actual ? actual->GetFileName() : nullptr;
      const auto type=actual ? actual->GetType() : nullptr;
      embedded=type && !std::strcmp(type,"MIDI") && (!filename || !*filename);
    }
    end(project,"Native MIDI source conversion",embedded ? -1 : 0);
  });
  if (!embedded) throw Error("NATIVE_RESULT","The host did not convert the MIDI source");
  return true;
}

struct MidiCycleMap {
  decltype(sdk_MIDI_GetPPQPosFromProjTime) to_ppq;
  decltype(sdk_MIDI_GetProjTimeFromPPQPos) to_time;
  MediaItem_Take* take;
  double ticks,ticks_per_qn;
  static constexpr double tolerance=1e-7;

  double ppq(double time) const { return to_ppq(take,time); }
  double beginning(double position) const { return std::floor((position+tolerance)/ticks)*ticks; }
};

MidiCycleMap midi_write_cycle_map(NativeTask& task,MediaItem_Take* take,double play_rate,PCM_source* source) {
  const auto length=reinterpret_cast<decltype(sdk_GetMediaSourceLength)>(task.host.native_function("GetMediaSourceLength"));
  const auto to_qn=reinterpret_cast<decltype(sdk_MIDI_GetProjQNFromPPQPos)>(task.host.native_function("MIDI_GetProjQNFromPPQPos"));
  const auto from_qn=reinterpret_cast<decltype(sdk_MIDI_GetPPQPosFromProjQN)>(task.host.native_function("MIDI_GetPPQPosFromProjQN"));
  const auto to_ppq=reinterpret_cast<decltype(sdk_MIDI_GetPPQPosFromProjTime)>(task.host.native_function("MIDI_GetPPQPosFromProjTime"));
  const auto to_time=reinterpret_cast<decltype(sdk_MIDI_GetProjTimeFromPPQPos)>(task.host.native_function("MIDI_GetProjTimeFromPPQPos"));
  if (!length || !to_qn || !from_qn || !to_ppq || !to_time)
    throw Error("NATIVE_UNAVAILABLE","Host MIDI source cycle mapping is unavailable");
  bool quarter_notes=false;
  const auto beats=length(source,&quarter_notes);
  const auto zero=to_qn(take,0);
  const auto ticks_per_qn=(from_qn(take,zero+1)-from_qn(take,zero))/play_rate;
  const auto extent=beats*ticks_per_qn;
  if (!quarter_notes || !(extent>=1 && extent<=INT32_MAX) || std::abs(extent-std::round(extent))>1e-6)
    throw Error("NATIVE_UNAVAILABLE","Host did not resolve an integral MIDI source cycle");
  return {to_ppq,to_time,take,std::round(extent),ticks_per_qn};
}

double midi_write_cycle_origin(const MidiWriteSession& session,const MidiCycleMap& map) {
  const auto start=map.ppq(session.blocks.front().time);
  if (!(start>=0 && start<=INT32_MAX)) invalid("MIDI write starts outside the supported source tick range");
  const auto first=map.beginning(start);
  for (const auto& block:session.blocks) {
    const auto begin=map.ppq(block.time);
    const auto end=map.ppq(block.time+static_cast<double>(block.frames)/session.rate);
    if (!(begin>=first-map.tolerance && end>begin && end<=first+map.ticks+map.tolerance && end<=INT32_MAX))
      invalid("MIDI write blocks must fit in one source cycle");
  }
  return first;
}

std::vector<MidiWriteSession::Block> split_midi_write_cycles(NativeTask& task,const MidiWriteSession& session,
                                                           const MidiCycleMap& map,bool& merge_overlaps) {
  struct SourceRange {
    double begin,end;
    bool closed=true;
    bool controllers=false;
    std::vector<std::pair<double,double>> notes;
  };
  std::vector<MidiWriteSession::Block> blocks;
  std::vector<SourceRange> ranges;
  MidiWriteSession::Active active{};
  std::array<unsigned char,16*128> velocities{};
  std::array<double,16*128> note_starts{};
  auto total_events=session.events;
  const auto note_event=[](int frame,int index,unsigned char velocity) {
    MIDI_event_t event{};
    event.frame_offset=frame;
    event.size=3;
    event.midi_message[0]=static_cast<unsigned char>((velocity ? 0x90 : 0x80)|(index/128));
    event.midi_message[1]=static_cast<unsigned char>(index%128);
    event.midi_message[2]=velocity;
    return event;
  };
  const auto notes_held=[&] {
    return std::any_of(active.begin(),active.begin()+64,[](unsigned word){ return word!=0; });
  };
  double last_cycle=-1,last_end=-1;
  for (const auto& block:session.blocks) {
    auto next=block.events.begin();
    auto cut=block.cc_cuts.begin();
    double begin=map.ppq(block.time);
    for (int first=0;first<block.frames;) {
      task.check();
      const auto time=block.time+static_cast<double>(first)/session.rate;
      const auto logical_end=cut==block.cc_cuts.end() ? block.frames : *cut;
      const auto end_ppq=map.ppq(block.time+static_cast<double>(logical_end)/session.rate);
      const auto ppq=begin;
      if (!(ppq>=0 && end_ppq>ppq && end_ppq<=INT32_MAX)) invalid("MIDI write is outside the supported source ticks");
      const auto cycle=map.beginning(ppq);
      const auto seam=cycle+map.ticks;
      const bool split=end_ppq>seam+map.tolerance;
      int limit=logical_end;
      if (split) {
        const auto frame=(map.to_time(session.take,seam)-block.time)*session.rate;
        if (session.subframe_cycles) {
          if (!(frame>first-1 && frame<logical_end))
            invalid("The host did not locate the MIDI cycle boundary");
          limit=static_cast<int>(std::ceil(frame-1e-6));
          if (limit<=first || limit>logical_end ||
              !(map.ppq(block.time+static_cast<double>(limit-1)/session.rate)<seam+map.tolerance) ||
              !(map.ppq(block.time+static_cast<double>(limit)/session.rate)+map.tolerance>=seam))
            invalid("MIDI source cycle has no distinct note write frame range");
        } else if (!(frame>first && frame<logical_end) || std::abs(frame-std::round(frame))>1e-6) {
          throw Error("NATIVE_UNAVAILABLE","MIDI source cycle does not align to a write frame");
        } else {
          limit=static_cast<int>(std::round(frame));
          if (limit<=first || limit>=logical_end) invalid("MIDI source cycle has no distinct write frame range");
        }
      }
      const bool contiguous=std::abs(time-last_end)<=1e-9;
      std::vector<MIDI_event_t> restarted;
      if (cycle!=last_cycle || !contiguous) {
        if (notes_held()) {
          if (!session.retrigger_cycle_notes || !contiguous || cycle!=last_cycle+map.ticks || blocks.empty())
            invalid("MIDI notes must end before a source cycle or write range changes");
          auto& prior=blocks.back();
          const auto last=map.ppq(prior.time+static_cast<double>(prior.frames-1)/session.rate);
          for (int index=0;index<static_cast<int>(velocities.size());++index) if (velocities[index]) {
            const auto final_tick=session.subframe_cycles ? cycle-1 : std::floor(last+map.tolerance);
            const auto start_tick=session.subframe_cycles ? std::round(note_starts[index]) : std::ceil(note_starts[index]-map.tolerance);
            if (!(final_tick>start_tick) ||
                total_events+2>MidiWriteSession::event_limit)
              invalid("A cross-cycle note cannot be closed at a distinct source tick");
            if (session.subframe_cycles)
              prior.generated_note_ticks.emplace_back(static_cast<int>(prior.events.size()),static_cast<int>(map.ticks)-1);
            prior.events.push_back(note_event(prior.frames-1,index,0));
            restarted.push_back(note_event(0,index,velocities[index]));
            note_starts[index]=ppq;
            total_events+=2;
          }
        }
        active.fill(0);
      }
      const auto cycle_time=map.to_time(session.take,cycle);
      if (!std::isfinite(cycle_time)) invalid("Host returned an invalid MIDI source cycle origin");
      SourceRange range{std::floor(ppq-cycle+map.tolerance),std::ceil((split ? seam : end_ppq)-cycle-map.tolerance)};
      range.closed=!notes_held();
      range.controllers=std::any_of(active.begin()+64,active.begin()+128,[](unsigned word){ return word!=0; });
      MidiWriteSession::Block part{time,limit-first,active,std::move(restarted),cycle_time,block.segment};
      if (session.subframe_cycles) {
        part.source_begin=ppq;
        part.source_end=split ? seam : end_ppq;
        for (int index=0;index<static_cast<int>(part.events.size());++index)
          part.generated_note_ticks.emplace_back(index,0);
      }
      for (const auto& event:part.events) {
        const int channel=event.midi_message[0]&15,key=event.midi_message[1];
        active[channel*4+key/32]|=1u<<(key%32);
      }
      const auto resumed=part.events.size();
      while (next!=block.events.end() && next->frame_offset<limit) {
        auto event=*next++;
        event.frame_offset-=first;
        part.events.push_back(event);
        const int channel=event.midi_message[0]&15,key=event.midi_message[1];
        const auto bit=1u<<(key%32);
        if (event.is_note()) {
          auto& word=active[channel*4+key/32];
          const int index=channel*128+key;
          if (session.retrigger_cycle_notes || session.last_cycle_write_wins) {
            const auto tick=map.ppq(time+static_cast<double>(event.frame_offset)/session.rate);
            if (event.is_note_on()) {
              velocities[index]=event.midi_message[2];
              note_starts[index]=tick;
            } else {
              if (resumed && note_starts[index]==ppq &&
                  std::floor(tick+map.tolerance)<=std::ceil(note_starts[index]-map.tolerance))
                invalid("A retriggered note must last at least one source tick");
              velocities[index]=0;
              if (session.last_cycle_write_wins) range.notes.emplace_back(std::round(note_starts[index]-cycle),std::round(tick-cycle));
            }
          }
          if (event.is_note_on()) word|=bit;
          else word&=~bit;
        } else {
          active[(16+channel)*4+key/32]|=bit;
          range.controllers=true;
        }
      }
      range.closed=range.closed && !notes_held();
      if (!session.retrigger_cycle_notes && (split || std::abs(end_ppq-seam)<=map.tolerance) && notes_held())
        invalid("MIDI notes must end before a source cycle boundary");
      ranges.push_back(std::move(range));
      if (blocks.size()>=128) throw Error("HANDLE_LIMIT","Too many source cycle blocks");
      blocks.push_back(std::move(part));
      first=limit;
      begin=session.subframe_cycles && split ? seam : map.ppq(block.time+static_cast<double>(first)/session.rate);
      if (cut!=block.cc_cuts.end() && first==*cut) ++cut;
      last_cycle=cycle;
      last_end=block.time+static_cast<double>(first)/session.rate;
    }
  }
  const auto cuts_note=[](double first,double last,double left,double right) {
    return first<right && last>left && (first<left || last>right);
  };
  std::vector<std::pair<double,double>> overlaps;
  std::sort(ranges.begin(),ranges.end(),[](const auto& a,const auto& b){ return a.begin<b.begin; });
  for (std::size_t i=0;i<ranges.size();++i) {
    task.check();
    const auto& a=ranges[i];
    for (std::size_t j=i+1;j<ranges.size() && ranges[j].begin<a.end;++j) {
      if (!session.last_cycle_write_wins) invalid("MIDI write ranges overlap within the source cycle");
      const auto& b=ranges[j];
      const auto left=b.begin,right=std::min(a.end,b.end);
      for (const auto* range:{&a,&b}) {
        if (!range->closed || range->controllers || std::any_of(range->notes.begin(),range->notes.end(),
              [&](const auto& note){ return cuts_note(note.first,note.second,left,right); }))
          merge_overlaps=true;
      }
      overlaps.emplace_back(left,right);
    }
  }
  if (!overlaps.empty() && !merge_overlaps) {
    const auto count=reinterpret_cast<decltype(sdk_MIDI_CountEvts)>(task.host.native_function("MIDI_CountEvts"));
    const auto get=reinterpret_cast<decltype(sdk_MIDI_GetNote)>(task.host.native_function("MIDI_GetNote"));
    int notes=0;
    if (!count || !get || !count(session.take,&notes,nullptr,nullptr) || notes<0)
      throw Error("NATIVE_UNAVAILABLE","Host could not inspect notes in overlapping source ranges");
    for (int index=0;index<notes;++index) {
      task.check();
      double first=0,last=0;
      bool selected=false,muted=false;
      int channel=0,pitch=0,velocity=0;
      if (!get(session.take,index,&selected,&muted,&first,&last,&channel,&pitch,&velocity) ||
          !std::isfinite(first) || !std::isfinite(last) || channel<0 || channel>=16)
        throw Error("NATIVE_RESULT","Host returned an invalid MIDI note in the overlap check");
      if ((session.mode&(1<<channel)) && std::any_of(overlaps.begin(),overlaps.end(),
          [&](const auto& range){ return cuts_note(first,last,range.first,range.second); }))
        merge_overlaps=true;
    }
  }
  return blocks;
}

struct MidiMergeEvent {
  int tick;
  unsigned char flags;
  std::string message;
  int order;
  int tick_order{};
  unsigned char curve_flags{};
  std::string curve;
  std::size_t input_block{};

  unsigned char status() const { return message.empty() ? 0 : static_cast<unsigned char>(message[0]); }
  int key() const { return (status()&15)*128+static_cast<unsigned char>(message[1]); }
  bool note() const { return message.size()==3 && (status()&0xe0)==0x80 &&
    static_cast<unsigned char>(message[1])<128 && static_cast<unsigned char>(message[2])<128; }
  bool control() const { return message.size()==3 && (status()&0xf0)==0xb0 &&
    static_cast<unsigned char>(message[1])<120 && static_cast<unsigned char>(message[2])<128; }
  bool bezier_data() const { return message.size()==12 && message.compare(0,7,"\xff\x0f" "CCBZ ")==0; }
};

MidiMergeEvent read_midi_merge_event(std::string_view& packed,std::int64_t& tick,int order) {
  std::int32_t delta=0;
  std::uint32_t size=0;
  if (packed.size()<9) invalid("Incomplete MIDI source event");
  std::memcpy(&delta,packed.data(),4);
  std::memcpy(&size,packed.data()+5,4);
  tick+=delta;
  if (delta<0 || tick>INT32_MAX || size>packed.size()-9) invalid("Expected an ordered MIDI source event stream");
  MidiMergeEvent event{static_cast<int>(tick),static_cast<unsigned char>(packed[4]),std::string(packed.substr(9,size)),order};
  packed.remove_prefix(9+size);
  return event;
}

std::string pack_midi_merge_events(NativeTask& task,const std::vector<MidiMergeEvent>& events) {
  std::string result;
  std::int32_t previous=0;
  const auto append=[&](std::int32_t at,unsigned char flags,const std::string& message) {
    const auto delta=at-previous;
    const auto size=static_cast<std::uint32_t>(message.size());
    if (result.size()+9+size>native_bulk_buffer_capacity) throw Error("HANDLE_LIMIT","Merged MIDI source byte limit reached");
    result.append(reinterpret_cast<const char*>(&delta),4);
    result.push_back(static_cast<char>(flags));
    result.append(reinterpret_cast<const char*>(&size),4);
    result+=message;
    previous=at;
  };
  for (const auto& event:events) {
    task.check();
    append(event.tick,event.flags,event.message);
    if (!event.curve.empty()) append(event.tick,event.curve_flags,event.curve);
  }
  return result;
}

int midi_state_selector(int controller) {
  return controller==101 ? 100 : controller==99 ? 98 : -1;
}

bool complete_midi_state_group(const std::vector<MidiMergeEvent>& events,const std::vector<std::size_t>& indices,
                              unsigned family,bool require_contiguous) {
  if (indices.empty()) return false;
  const auto& first=events[indices.front()];
  const auto status=first.status();
  const auto flags=first.flags;
  for (std::size_t i=0;i<indices.size();++i) {
    const auto& event=events[indices[i]];
    if ((require_contiguous && indices[i]!=indices.front()+i) || ((event.flags^flags)&(require_contiguous ? 3u : 2u)) ||
        (event.flags&~3u) ||
        (event.status()&15)!=(status&15) || event.message.size()<2 ||
        !std::all_of(event.message.begin()+1,event.message.end(),[](unsigned char byte){return byte<128;})) return false;
  }
  const auto controller=[&](std::size_t i) {
    const auto& event=events[indices[i]];
    return event.control() ? event.key()%128 : -1;
  };
  if (family==1) return indices.size()==3 && controller(0)==0 && controller(1)==32 &&
    events[indices[2]].message.size()==2 && (events[indices[2]].status()&0xf0)==0xc0;
  if (indices.size()<5 || indices.size()>6) return false;
  const int select_high=controller(0),restore_high=controller(indices.size()-2),data=controller(2);
  return midi_state_selector(select_high)>=0 && controller(1)==midi_state_selector(select_high) &&
    midi_state_selector(restore_high)>=0 && controller(indices.size()-1)==midi_state_selector(restore_high) &&
    !(select_high==101 && static_cast<unsigned char>(first.message[2])==127 &&
      static_cast<unsigned char>(events[indices[1]].message[2])==127) &&
    (indices.size()==6 ? data==6 && controller(3)==38 : data==6 || data==96 || data==97);
}

void verify_midi_state_gap(NativeTask& task,const std::vector<MidiMergeEvent>& events,std::size_t first,std::size_t last,int channel,
                           bool bank_notes=false) {
  for (auto i=first;i<last;++i) {
    task.check();
    const auto& between=events[i];
    const auto status=between.status();
    const int kind=status&0xf0;
    const bool independent=kind==0xa0 || kind==0xd0 || kind==0xe0 || (bank_notes && (kind==0x80 || kind==0x90));
    if (status<0x80 || status>=0xf0 || ((status&15)==channel && !independent) ||
        between.message.size()!=(kind==0xc0 || kind==0xd0 ? 2 : 3) ||
        !std::all_of(between.message.begin()+1,between.message.end(),[](unsigned char byte){return byte<128;}))
      invalid("An interleaved MIDI state group accepts notes, pressure, pitch bend, or messages on other channels");
  }
}

void verify_midi_state_slots(const Json& match,const std::vector<MidiMergeEvent>& original,
    const std::vector<std::size_t>& indices,std::size_t tick_start,
    const std::vector<MidiMergeEvent>& generated,std::size_t first,std::size_t last) {
  if (indices.size()!=last-first || match.size()!=indices.size())
    invalid("Explicit MIDI state replacement requires one match per event");
  for (std::size_t i=0;i<indices.size();++i) {
    const auto& expected=match[i];
    const auto index=indices[i];
    const auto& event=original[index];
    const auto& replacement=generated[first+i];
    if (!expected.is_array() || expected.size()!=3 || !expected[2].is_array() ||
        expected[2].size()!=event.message.size() ||
        integer(expected[0],0,static_cast<int>(original.size()))!=static_cast<int>(index-tick_start) ||
        integer(expected[1],0,255)!=event.flags)
      invalid("MIDI state slot no longer matches the source");
    for (std::size_t n=0;n<event.message.size();++n)
      if (integer(expected[2][n],0,255)!=static_cast<unsigned char>(event.message[n]))
        invalid("MIDI state bytes no longer match the source");
    if (event.status()!=replacement.status() ||
        (event.control() && (!replacement.control() || event.message[1]!=replacement.message[1])))
      invalid("Explicit MIDI state replacement must preserve each message type and controller");
  }
}

Json write_midi_state(NativeTask& task,const Json& args,MediaItem_Take* take,PCM_source* source) {
  require_midi_write_stopped(task);
  if ((args.size()!=3 && args.size()!=4) || !args[2].is_array() || args[2].empty() ||
      args[2].size()>MidiWriteSession::event_limit ||
      (args.size()==4 && (!args[3].is_object() || args[3].size()!=args[3].contains("pooled")+args[3].contains("replace") ||
                         (args[3].contains("pooled") && !args[3].at("pooled").is_boolean()) ||
                         (args[3].contains("replace") && !args[3].at("replace").is_boolean()))))
    invalid("Expected MIDI state groups and optional pooled or replace settings");
  const auto path=source->GetFileName();
  if (path && *path) throw Error("NATIVE_UNAVAILABLE","MIDI state writes require an in-project source");
  const auto play_rate=reinterpret_cast<decltype(sdk_GetMediaItemTakeInfo_Value)>(task.host.native_function("GetMediaItemTakeInfo_Value"));
  if (!play_rate) throw Error("NATIVE_UNAVAILABLE","Host MIDI take timing is unavailable");
  const auto map=midi_write_cycle_map(task,take,play_rate(take,"D_PLAYRATE"),source);
  auto members=midi_pool_members(task,source,take,args.size()==4 && args[3].value("pooled",false));
  const bool replace=args.size()==4 && args[3].value("replace",false);
  struct StateGroup {
    std::size_t first,last;
    const Json* match;
    const Json* separate;
  };
  struct StatePosition {
    unsigned families=0;
    std::array<std::vector<StateGroup>,2> generated;
    std::array<std::vector<std::size_t>,2> existing;
  };
  std::map<std::pair<int,int>,StatePosition> inserted;
  std::vector<MidiMergeEvent> events;
  for (const auto& group:args[2]) {
    task.check();
    if (!group.is_object() || !group.contains("ppq") || !group.contains("channel"))
      invalid("Expected a MIDI state group with source PPQ and channel");
    const int tick=integer(group["ppq"],0,static_cast<int>(map.ticks)-1);
    const int channel=integer(group["channel"],1,16)-1;
    const auto match=group.find("match");
    const bool explicit_match=match!=group.end();
    const auto separate=group.find("separate");
    const bool separated=separate!=group.end();
    if (explicit_match && (!replace || !match->is_array() || match->size()<3 || match->size()>6))
      invalid("MIDI state slot matches require replace true and three to six entries");
    if (separated && (!explicit_match || !group.contains("bank") ||
        !separate->is_object() || separate->size()!=3+separate->contains("maxShiftTicks")+separate->contains("restore")+
          separate->contains("retainOriginal") || !separate->contains("programPpq") ||
        !separate->contains("notePpq") ||
        separate->contains("noteMatch")==separate->contains("noteMatches") ||
        (separate->contains("retainOriginal") && separate->at("retainOriginal")!=true)))
      invalid("A separated Bank/Program write requires an exact group and three timing fields");
    const auto start=events.size();
    const auto emit=[&](std::string bytes) {
      if (events.size()>=MidiWriteSession::event_limit) throw Error("HANDLE_LIMIT","MIDI state event limit reached");
      events.push_back({tick,0,std::move(bytes),0});
    };
    const auto cc=[&](int key,int value) {
      emit({static_cast<char>(0xb0|channel),static_cast<char>(key),static_cast<char>(value)});
    };
    const auto select=[&](const Json& parameter,bool nrpn) {
      if (!parameter.is_array() || parameter.size()!=2) invalid("Expected a MIDI parameter number with two bytes");
      const int high=integer(parameter[0],0,127),low=integer(parameter[1],0,127);
      cc(nrpn ? 99 : 101,high);
      cc(nrpn ? 98 : 100,low);
    };
    unsigned family;
    if (group.contains("bank")) {
      const auto& bank=group["bank"];
      if (group.size()!=3+explicit_match+separated || !bank.is_array() || bank.size()!=3)
        invalid("Expected Bank Select MSB, LSB and Program Change");
      cc(0,integer(bank[0],0,127));
      cc(32,integer(bank[1],0,127));
      emit({static_cast<char>(0xc0|channel),static_cast<char>(integer(bank[2],0,127))});
      family=1;
    } else {
      const bool nrpn=group.contains("nrpn");
      if (group.size()!=5+explicit_match || nrpn==group.contains("rpn") || group.contains("value")==group.contains("step") ||
          !group.contains("restore")) invalid("Expected an RPN or NRPN, a value or step and explicit selector restoration");
      const auto& parameter=group[nrpn ? "nrpn" : "rpn"];
      if (!nrpn && parameter==Json::array({127,127})) invalid("The null RPN cannot receive a value");
      select(parameter,nrpn);
      if (group.contains("step")) {
        const auto step=integer(group["step"],-1,1);
        if (!step) invalid("An RPN or NRPN step must be -1 or 1");
        cc(step>0 ? 96 : 97,0);
      } else {
        const auto& value=group["value"];
        if (!value.is_array() || value.empty() || value.size()>2) invalid("Expected one or two Data Entry bytes");
        cc(6,integer(value[0],0,127));
        if (value.size()==2) cc(38,integer(value[1],0,127));
      }
      const auto& restore=group["restore"];
      if (restore.is_null()) {cc(101,127);cc(100,127);}
      else {
        if (!restore.is_object() || restore.size()!=1 || !(restore.contains("rpn") || restore.contains("nrpn")))
          invalid("Expected a prior MIDI parameter selection or null");
        const bool restore_nrpn=restore.contains("nrpn");
        select(restore[restore_nrpn ? "nrpn" : "rpn"],restore_nrpn);
      }
      family=2;
    }
    auto& same_tick=inserted[{tick,channel}];
    auto& replacements=same_tick.generated[family-1];
    if (!replacements.empty() && (!explicit_match || !replacements.front().match))
      invalid("Same-tick state groups require explicit matches for every group");
    same_tick.families|=family;
    replacements.push_back({start,events.size(),explicit_match ? &*match : nullptr,separated ? &*separate : nullptr});
  }
  auto added=events.size();
  transact_raw_midi(task,take,std::move(members),"Native MIDI state write",[&](std::string_view packed) {
    std::vector<MidiMergeEvent> original;
    std::int64_t tick=0;
    while (!packed.empty()) {
      task.check();
      auto event=read_midi_merge_event(packed,tick,0);
      const auto found=inserted.find({event.tick,event.status()&15});
      if (found!=inserted.end()) {
        const int controller=(event.status()&0xf0)==0xb0 && event.message.size()>=2 ? event.key()%128 : -1;
        const bool bank=controller==0 || controller==32 || (event.status()&0xf0)==0xc0;
        const bool parameter=controller==6 || controller==38 || (controller>=96 && controller<=101);
        const unsigned family=bank ? 1 : parameter ? 2 : 0;
        if (found->second.families&family) {
          if (!replace) invalid("An existing MIDI state message collides at the requested channel and PPQ");
          found->second.existing[family-1].push_back(original.size());
        }
      }
      original.push_back(std::move(event));
    }
    std::vector<bool> remove(original.size(),false);
    std::vector<bool> spliced(events.size(),false);
    std::map<std::size_t,std::pair<std::size_t,std::size_t>> replacements;
    struct SeparatedBank {
      int channel,from,program,note,restore_tick;
      std::size_t bank_index,next_bank,first,last;
      std::vector<std::pair<std::size_t,std::size_t>> notes;
      std::vector<std::size_t> restore;
      std::optional<std::array<int,3>> restore_bank;
      std::array<std::optional<std::size_t>,3> restore_replacement{};
    };
    std::vector<SeparatedBank> separated_banks;
    for (const auto& [position,state]:inserted) for (unsigned family=1;family<=2;++family) {
      const auto& existing=state.existing[family-1];
      const auto& generated=state.generated[family-1];
      if (generated.empty()) continue;
      if (!generated.front().match) {
        if (existing.empty()) continue;
        const auto& [first,last,match,separate]=generated.front();
        if (!complete_midi_state_group(original,existing,family,true))
          invalid("Cannot replace an incomplete or interleaved MIDI state group");
        replacements.emplace(existing.front(),std::pair{first,last});
        for (auto i=first;i<last;++i) events[i].flags=original[existing.front()].flags;
        for (const auto i:existing) remove[i]=true;
        std::fill(spliced.begin()+first,spliced.begin()+last,true);
        continue;
      }
      const auto tick_start=static_cast<std::size_t>(std::lower_bound(original.begin(),original.end(),position.first,
        [](const MidiMergeEvent& event,int tick){return event.tick<tick;})-original.begin());
      const auto tick_count=static_cast<std::size_t>(std::upper_bound(original.begin()+tick_start,original.end(),position.first,
        [](int tick,const MidiMergeEvent& event){return tick<event.tick;})-original.begin());
      const bool separated_chain=family==1 && std::any_of(generated.begin(),generated.end(),
        [](const auto& group){return group.separate!=nullptr;});
      auto replacement=generated.begin();
      for (std::size_t offset=0;offset<existing.size();) {
        task.check();
        std::size_t count=family==1 ? 3 : 5;
        if (family==2 && existing.size()-offset>=4) {
          const auto& fourth=original[existing[offset+3]];
          if (fourth.control() && fourth.key()%128==38) ++count;
        }
        if (count>existing.size()-offset)
          invalid("Cannot replace an incomplete MIDI state group");
        const std::vector<std::size_t> indices(existing.begin()+offset,existing.begin()+offset+count);
        if (!complete_midi_state_group(original,indices,family,false))
          invalid("Cannot replace an incomplete or inconsistent MIDI state group");
        if (offset) verify_midi_state_gap(task,original,existing[offset-1]+1,indices.front(),position.second,separated_chain);
        for (std::size_t i=1;i<count;++i)
          verify_midi_state_gap(task,original,indices[i-1]+1,indices[i],position.second,family==1);
        offset+=count;
        if (replacement==generated.end()) continue;
        const auto& [first,last,match,separate]=*replacement;
        const auto& slot=match->front();
        if (!slot.is_array() || slot.size()!=3) invalid("Expected an exact MIDI state slot");
        const auto index=tick_start+integer(slot[0],0,static_cast<int>(original.size()));
        if (index>indices.front()) continue;
        if (index!=indices.front()) invalid("MIDI state matches must identify distinct groups in source order");
        verify_midi_state_slots(*match,original,indices,tick_start,events,first,last);
        const bool retain_original=separate && separate->contains("retainOriginal");
        if (separate) {
          const int at=position.first,channel=position.second,end=static_cast<int>(map.ticks)-1;
          const int program=integer(separate->at("programPpq"),0,end);
          const int next_note=integer(separate->at("notePpq"),0,end);
          const int max_shift=separate->contains("maxShiftTicks") ? integer(separate->at("maxShiftTicks"),1,end) : 64;
          if (program<=at || next_note<=program || next_note-at>max_shift)
            invalid("A separated Bank/Program write requires increasing PPQ within the specified tick budget");
          const auto next_bank=offset<existing.size() ? existing[offset] : tick_count;
          const bool retained_nonterminal=retain_original && next_bank!=tick_count;
          if (retain_original && ((original[indices.front()].flags&2) ||
              (retained_nonterminal && separate->contains("restore"))))
            invalid("A retained non-terminal Bank/Program group requires explicitly moving competing groups");
          int restore_tick=next_note;
          std::vector<std::size_t> restore;
          std::optional<std::array<int,3>> restore_bank;
          if (const auto requested=separate->find("restore"); requested!=separate->end()) {
            if (!requested->is_object() || requested->size()!=2+requested->contains("bank") || !requested->contains("ppq") ||
                !requested->contains("match") || next_bank==tick_count)
              invalid("Explicit restoration requires the terminal Bank/Program group");
            if (const auto bank=requested->find("bank");bank!=requested->end()) {
              if (!bank->is_array() || bank->size()!=3) invalid("Expected a restored Bank MSB, LSB and Program");
              restore_bank=std::array{integer((*bank)[0],0,127),integer((*bank)[1],0,127),integer((*bank)[2],0,127)};
            }
            restore_tick=integer(requested->at("ppq"),0,end);
            if (restore_tick<=next_note || restore_tick-at>max_shift)
              invalid("Restoration must follow the moved note within the specified tick budget");
            restore.assign(existing.end()-3,existing.end());
            const auto& terminal=requested->at("match");
            if (!terminal.is_array() || terminal.size()!=3 || original[indices.front()].flags&2 ||
                !complete_midi_state_group(original,restore,1,false) || original[restore.front()].flags&2)
              invalid("Restoration requires an unmuted terminal Bank/Program group identified by exact source slots");
            for (std::size_t i=0;i<restore.size();++i) {
              const auto& terminal_slot=terminal[i];
              const auto& event=original[restore[i]];
              if (!terminal_slot.is_array() || terminal_slot.size()!=3 || !terminal_slot[2].is_array() ||
                  terminal_slot[2].size()!=event.message.size() ||
                  tick_start+integer(terminal_slot[0],0,static_cast<int>(original.size()))!=restore[i] ||
                  integer(terminal_slot[1],0,255)!=event.flags)
                invalid("The terminal Bank/Program slots changed");
              for (std::size_t j=0;j<event.message.size();++j)
                if (integer(terminal_slot[2][j],0,j==0?255:127)!=static_cast<unsigned char>(event.message[j]))
                  invalid("The terminal Bank/Program bytes changed");
            }
          }
          const auto matches=separate->contains("noteMatch") ? Json::array({separate->at("noteMatch")}) : separate->at("noteMatches");
          if (!matches.is_array() || matches.empty() || matches.size()>128)
            invalid("Expected one to 128 exact later Note On matches");
          struct MatchedNote { std::size_t on,off; unsigned active=0; };
          std::map<int,MatchedNote> notes;
          std::set<std::size_t> on_indices;
          for (const auto& note:matches) {
            if (!note.is_array() || note.size()!=3 || !note[2].is_array() || note[2].size()!=3)
              invalid("Expected an exact later Note On match");
            const auto on=tick_start+integer(note[0],0,static_cast<int>(original.size()));
            if (on<=indices.back() || on>=next_bank)
              invalid("The note must follow its Program Change and precede the next Bank Select");
            const auto& start=original[on];
            if (start.tick!=at || !start.note() || start.status()!=(0x90|channel) || !start.message[2] ||
                integer(note[1],0,255)!=start.flags || ((!restore.empty() || retain_original) && (start.flags&2)))
              invalid("The matched Note On changed or is not on the source tick");
            for (std::size_t i=0;i<3;++i)
              if (integer(note[2][i],0,127+(i==0?128:0))!=static_cast<unsigned char>(start.message[i]))
                invalid("The matched Note On bytes changed");
            if (!notes.emplace(start.key(),MatchedNote{on,original.size()}).second)
              invalid("Separated notes require distinct pitches");
            on_indices.insert(on);
          }
          const int shift=next_note-at;
          bool kept_note=false;
          for (std::size_t i=0;i<original.size();++i) {
            task.check();
            const auto& event=original[i];
            const auto status=event.status();
            const bool same_channel=status>=0x80 && status<0xf0 && (status&15)==channel;
            const bool retained_note=retain_original && i>indices.back() && i<next_bank &&
              status==(0x90|channel) && event.note() && event.message[2] && !(event.flags&2) && !notes.count(event.key());
            kept_note|=retained_note;
            if (same_channel && !on_indices.count(i) && ((!retained_note && i>indices.back() && i<next_bank) ||
                (event.tick>at && event.tick<=restore_tick)))
              invalid("Another same-channel event occupies the separated Bank/Program span");
            if (!event.note()) continue;
            const auto found=notes.find(event.key());
            if (found==notes.end()) continue;
            auto& note=found->second;
            const bool starts=(status&0xf0)==0x90 && event.message[2]!=0;
            if (i<note.on) {
              if (starts) ++note.active;
              else if (note.active) --note.active;
            } else if (i==note.on) {
              if (note.active) invalid("The selected Note On overlaps another note of the same pitch");
            } else if (note.off==original.size()) {
              if (starts || event.tick<=at || event.tick>end-shift || ((event.flags^original[note.on].flags)&2))
                invalid("Expected an unambiguous Note Off within the source and with matching mute state");
              note.off=i;
            } else if (event.tick<=original[note.off].tick+shift) {
              invalid("The shifted note would touch another event of the same pitch");
            }
          }
          if (retained_nonterminal && !kept_note)
            invalid("A retained non-terminal Bank/Program group must keep an unmuted Note On");
          SeparatedBank edit{channel,at,program,next_note,restore_tick,indices.front(),next_bank,first,last,{},std::move(restore),restore_bank};
          for (const auto& [key,note]:notes) {
            if (note.off==original.size()) invalid("No matching Note Off for the separated note");
            edit.notes.emplace_back(note.on,note.off);
          }
          separated_banks.push_back(std::move(edit));
        }
        for (std::size_t i=0;i<count;++i) {
          events[first+i].flags=original[indices[i]].flags;
          replacements.emplace(indices[i],std::pair{first+i,first+i+1});
          remove[indices[i]]=!retain_original;
        }
        std::fill(spliced.begin()+first,spliced.begin()+last,true);
        ++replacement;
      }
      if (replacement!=generated.end()) invalid("The matched MIDI state group does not exist");
    }
    std::vector<int> state_ticks;
    state_ticks.reserve(events.size());
    for (const auto& event:events) state_ticks.push_back(static_cast<int>(event.tick));
    for (const auto& edit:separated_banks)
      std::fill(state_ticks.begin()+edit.first,state_ticks.begin()+edit.last,edit.program);
    for (auto& edit:separated_banks) {
      task.check();
      if (!remove[edit.bank_index] && edit.next_bank<original.size() && original[edit.next_bank].tick==edit.from) {
        const auto start=std::lower_bound(original.begin(),original.end(),edit.from,
          [](const MidiMergeEvent& event,int tick){return event.tick<tick;});
        unsigned retained=0;
        for (auto it=start;it!=original.end() && it->tick==edit.from;++it) {
          task.check();
          const auto status=it->status();
          if ((status&15)!=edit.channel || remove[it-original.begin()]) continue;
          if ((status&0xf0)==0xc0 || (it->control() && (it->key()%128==0 || it->key()%128==32))) ++retained;
        }
        if (retained!=3) invalid("Move other Bank/Program groups off the retained source tick");
      }
      for (std::size_t slot=0;slot<edit.restore.size();++slot) {
        const auto index=edit.restore[slot];
        const auto* message=&original[index];
        if (remove[index]) {
          const auto replacement=replacements.find(index);
          if (!edit.restore_bank || replacement==replacements.end() ||
              replacement->second.second!=replacement->second.first+1 || state_ticks[replacement->second.first]!=edit.from)
            invalid("A changed terminal Bank/Program group requires explicit restoration and an in-place replacement");
          const auto event_index=replacement->second.first;
          edit.restore_replacement[slot]=event_index;
          message=&events[event_index];
        }
        if (edit.restore_bank && static_cast<unsigned char>(message->message.back())!=(*edit.restore_bank)[slot])
          invalid("Explicit restoration does not match the terminal Bank/Program after editing");
      }
      if (edit.restore.empty() && edit.next_bank<original.size() && original[edit.next_bank].tick==edit.from) {
        const auto next=std::find_if(separated_banks.begin(),separated_banks.end(),
          [&](const auto& other){return other.bank_index==edit.next_bank;});
        if (next==separated_banks.end() || edit.note>=next->program)
          invalid("Separated Bank/Program groups must move an ordered suffix of the original groups");
      }
      for (const auto& other:separated_banks) {
        if (&edit==&other || edit.channel!=other.channel) continue;
        const bool off_collision=std::any_of(edit.notes.begin(),edit.notes.end(),[&](const auto& pair) {
          const auto end=original[pair.second].tick+edit.note-edit.from;
          return end>=(edit.from==other.from ? other.program : other.from) && end<=other.restore_tick;
        });
        const bool same_tick_collision=edit.from==other.from && edit.bank_index<other.bank_index &&
          edit.restore_tick>=other.program;
        if (same_tick_collision || (edit.from!=other.from && edit.from<=other.restore_tick && other.from<=edit.restore_tick) || off_collision)
          invalid("Separated Bank/Program writes overlap on one channel");
      }
      for (std::size_t i=0;i<events.size();++i) {
        const auto& event=events[i];
        const bool earlier_split=state_ticks[i]!=event.tick && event.tick==edit.from && state_ticks[i]<edit.program;
        const bool terminal=std::find(edit.restore_replacement.begin(),edit.restore_replacement.end(),i)!=edit.restore_replacement.end();
        if ((i<edit.first || i>=edit.last) && (event.status()&15)==edit.channel && !earlier_split &&
            !terminal && state_ticks[i]>=edit.from && state_ticks[i]<=edit.restore_tick)
          invalid("Another MIDI state write occupies the separated Bank/Program span");
      }
    }
    for (const auto& edit:separated_banks) {
      for (const auto& [on,off]:edit.notes) {
        original[on].tick=edit.note;
        original[off].tick+=edit.note-edit.from;
      }
      for (auto i=edit.first;i<edit.last;++i) events[i].tick=edit.program;
    }
    std::vector<MidiMergeEvent> combined;
    combined.reserve(events.size()+original.size());
    for (const auto& edit:separated_banks) for (std::size_t slot=0;slot<edit.restore.size();++slot) {
      if (added>=MidiWriteSession::event_limit) throw Error("HANDLE_LIMIT","MIDI state event limit reached");
      const auto replacement=edit.restore_replacement[slot];
      auto event=replacement ? events[*replacement] : original[edit.restore[slot]];
      event.tick=edit.restore_tick;
      event.flags=0;
      combined.push_back(std::move(event));
      ++added;
    }
    for (std::size_t i=0;i<events.size();++i) if (!spliced[i]) combined.push_back(std::move(events[i]));
    for (std::size_t i=0;i<original.size();++i) {
      if (const auto found=replacements.find(i); found!=replacements.end())
        for (auto j=found->second.first;j<found->second.second;++j) combined.push_back(std::move(events[j]));
      if (!remove[i]) combined.push_back(std::move(original[i]));
    }
    std::stable_sort(combined.begin(),combined.end(),[](const auto& a,const auto& b){return a.tick<b.tick;});
    return pack_midi_merge_events(task,combined);
  });
  return Json{{"groups",args[2].size()},{"events",added}};
}

std::string merge_midi_cycle_hold(NativeTask& task,const MidiWriteSession& session,const MidiCycleMap& map,
                                 std::string_view packed) {
  std::vector<MidiMergeEvent> events;
  std::array<bool,2048> occupied{};
  std::int64_t tick=0;
  while (!packed.empty()) {
    task.check();
    auto event=read_midi_merge_event(packed,tick,0);
    if (event.tick>map.ticks) invalid("Cycle hold requires an unchanged source extent");
    if (event.note()) occupied[event.key()]=true;
    events.push_back(std::move(event));
  }
  if (events.empty() || events.back().tick!=map.ticks || events.back().message!=std::string("\xb0\x7b\0",3))
    invalid("Cycle hold requires the native MIDI source terminator at the loop boundary");
  std::array<int,2048> note_starts;
  note_starts.fill(-1);
  const auto first=map.ppq(session.blocks.front().time);
  const auto cycle=map.beginning(first);
  if (!(first>=0 && first<INT32_MAX)) invalid("Invalid cycle hold source start");
  std::size_t added=0;
  for (const auto& block:session.blocks) {
    task.check();
    const auto end=map.ppq(block.time+static_cast<double>(block.frames)/session.rate);
    if (!(end<=cycle+map.ticks*2+map.tolerance && end<=INT32_MAX))
      invalid("Cycle hold requires a contiguous write across at most two adjacent source cycles");
    for (const auto& input:block.events) {
      const auto position=map.ppq(block.time+static_cast<double>(input.frame_offset)/session.rate);
      if (!(position>=first && position<=INT32_MAX)) invalid("Invalid cycle hold event position");
      const auto origin=map.beginning(position);
      const auto at=static_cast<int>(std::round(position-origin));
      MidiMergeEvent event{at,0,std::string(reinterpret_cast<const char*>(input.midi_message),3),0};
      if (!event.note() || occupied[event.key()] || at<=0 || at>=map.ticks)
        invalid("Cycle hold requires note-only writing to unused pitches, away from the exact seam");
      auto& start=note_starts[event.key()];
      if (input.is_note_on()) {
        if (origin!=cycle || start!=-1) invalid("Expected one unique Note On in the first source cycle");
        start=at;
      } else {
        if (origin!=cycle+map.ticks || start<=at) invalid("Expected the unique Note Off early in the next source cycle");
        occupied[event.key()]=true;
        start=-1;
      }
      events.push_back(std::move(event));
      ++added;
    }
  }
  if (!added || std::any_of(note_starts.begin(),note_starts.end(),[](int start){return start>=0;}))
    invalid("Cycle hold requires explicit unique Note On and Note Off pairs");
  std::stable_sort(events.begin(),events.end(),[](const auto& a,const auto& b){return a.tick<b.tick;});
  return pack_midi_merge_events(task,events);
}

std::pair<int,int> midi_merge_ticks(double begin,double end,const MidiCycleMap& map,double cycle) {
  const auto left=static_cast<int>(std::floor(begin-cycle+map.tolerance));
  const auto right=static_cast<int>(std::ceil(end-cycle-map.tolerance));
  if (left<0 || right<=left || right>map.ticks) invalid("Invalid MIDI merge source range");
  return {left,right};
}

std::pair<int,int> midi_merge_range(const MidiWriteSession::Block& block,const MidiCycleMap& map,int rate,double cycle) {
  if (block.source_begin>=0) return midi_merge_ticks(block.source_begin,block.source_end,map,cycle);
  return midi_merge_ticks(map.ppq(block.time),map.ppq(block.time+static_cast<double>(block.frames)/rate),map,cycle);
}

class MidiCurveState final : public ProjectStateContext {
public:
  std::vector<std::string> lines;
  void rewind() {next_=0;}
  void AddLine(const char*,...) override {}
  int GetLine(char* buffer,int length) override {
    if (next_==lines.size() || length<=0 || lines[next_].size()>=static_cast<std::size_t>(length)) return -1;
    std::memcpy(buffer,lines[next_].c_str(),lines[next_].size()+1);
    ++next_;
    return 0;
  }
  INT64 GetOutputSize() override { return 0; }
  int GetTempFlag() override { return flag_; }
  void SetTempFlag(int flag) override { flag_=flag; }

private:
  std::size_t next_{};
  int flag_=PROJSTATECTX_SAVE_LOAD;
};

struct MidiCurveWrite {
  std::vector<std::pair<int,int>> ranges;
  std::map<int,int> values;
  bool paired=false;
};

using MidiCurveTrace=std::vector<std::pair<int,int>>;
using MidiCurveTraces=std::map<int,MidiCurveTrace>;
constexpr int midi_curve_block_frames=480;

struct MidiPreparationTempo {
  std::tuple<int,int,double> initial;
  std::vector<std::tuple<double,int,double,double,int,int,bool>> markers;
  bool matches(const MidiPreparationTempo& other) const {
    return initial==other.initial && markers==other.markers;
  }
};

struct MidiCurveCheck {
  MidiCurveTrace trace;
  int begin{},end{};
};

struct MidiCurvePreparation {
#ifdef REAWEB_CC_PREPARE_PROFILE
  struct Timing {
    using Clock=std::chrono::steady_clock;
    double& total;
    Clock::time_point start=Clock::now();
    ~Timing() {total+=std::chrono::duration<double,std::micro>(Clock::now()-start).count();}
  };
  double session_clone_us=0,decoder_state_us=0,decode_us=0,lane_fit_us=0,lane_cache_us=0;
  double decoder_create_us=0,decoder_load_us=0,decoder_samples_us=0;
  std::size_t decoder_state_copies=0,lane_event_copies=0;
#endif
  struct Pause {};
  struct UnsharedReference {};
  struct Window {
    int begin,end;
    std::set<int> lanes,pairs;
    const std::vector<std::string>* state;
    std::shared_ptr<const MidiCurveTraces> traces;
  };
  struct CompletedLane {
    std::size_t first_window,last_window;
    int first_order,last_order;
    std::vector<MidiMergeEvent> events;
    std::vector<MidiCurveCheck> checks;
  };
  int revision{};
  MidiPreparationTempo tempo;
  std::string before,packed;
  std::vector<Window> windows;
  std::set<std::vector<std::string>> states;
  std::set<std::pair<int,int>> unshared_references;
  std::map<int,CompletedLane> completed_lanes;
  std::size_t cursor{},events{},state_bytes{};
  std::size_t lane_cache_bytes{},reused_lanes{};
  std::size_t reused_windows{};
  unsigned work{};
  std::size_t decoder_loads{};
  std::size_t reference_reads{};
  std::size_t shared_reference_windows{};
  std::size_t shared_reference_prefixes{};
  std::size_t closed_notes{};
  bool ready=false;

  template<class Decode>
  const MidiCurveTraces& trace(NativeTask& task,int begin,int end,const std::set<int>& lanes,
                        const std::set<int>& pairs,const std::vector<std::string>* state,Decode decode) {
    // Each retry starts from the same verified source and replays the same decoder sequence.
    if (cursor<windows.size()) {
      const auto& saved=windows[cursor++];
      if (saved.begin!=begin || saved.end!=end || saved.lanes!=lanes || saved.pairs!=pairs ||
          bool(saved.state)!=bool(state) || (state && *saved.state!=*state))
        throw Error("INVALID_HANDLE","MIDI preparation no longer matches the original decode");
      return *saved.traces;
    }
    if (work>=4 || std::chrono::steady_clock::now()+std::chrono::milliseconds(7)>=task.deadline)
      throw Pause{};
    if (windows.size()>=256) throw Error("HANDLE_LIMIT","MIDI preparation window limit reached");
    const std::vector<std::string>* signature=nullptr;
    if (state) {
#ifdef REAWEB_CC_PREPARE_PROFILE
      Timing elapsed{decoder_state_us};
#endif
      auto found=states.find(*state);
      if (found==states.end()) {
        std::size_t bytes=0;
        for (const auto& line:*state) bytes+=sizeof(std::string)+line.size();
        if (state_bytes+bytes>2*native_bulk_buffer_capacity)
          throw Error("HANDLE_LIMIT","MIDI preparation decoder state limit reached");
        found=states.insert(*state).first;
        state_bytes+=bytes;
#ifdef REAWEB_CC_PREPARE_PROFILE
        ++decoder_state_copies;
#endif
      }
      signature=&*found;
    }
    const auto duplicate=std::find_if(windows.begin(),windows.end(),[&](const Window& window) {
      return window.begin==begin && window.end==end && window.state==signature &&
        window.lanes==lanes && window.pairs==pairs;
    });
    if (duplicate!=windows.end()) {
      auto traces=duplicate->traces;
      windows.push_back({begin,end,lanes,pairs,signature,std::move(traces)});
      ++cursor;
      ++reused_windows;
      if (!state && lanes.size()>1) ++shared_reference_windows;
      return *windows.back().traces;
    }
    // A reference starts on a fresh duplicate. Whole blocks with identical starts have the same decode history.
    if (!state && lanes.size()>1 && (end-begin)%midi_curve_block_frames==0) {
      const auto longer=std::find_if(windows.begin(),windows.end(),[&](const Window& window) {
        return !window.state && window.begin==begin && window.end>end && window.lanes==lanes && window.pairs==pairs;
      });
      if (longer!=windows.end()) {
        MidiCurveTraces prefix;
        std::size_t count=0;
        for (const auto& [key,points]:*longer->traces) {
          auto last=std::lower_bound(points.begin(),points.end(),end,[](const auto& point,int frame) {return point.first<frame;});
          count+=static_cast<std::size_t>(last-points.begin());
          prefix.try_emplace(key,points.begin(),last);
        }
        if (events+count<=32*MidiWriteSession::event_limit) {
          events+=count;
          windows.push_back({begin,end,lanes,pairs,signature,std::make_shared<const MidiCurveTraces>(std::move(prefix))});
          ++cursor;
          ++reused_windows;
          ++shared_reference_windows;
          ++shared_reference_prefixes;
          ++work;
          return *windows.back().traces;
        }
      }
    }
    auto result=[&] {
#ifdef REAWEB_CC_PREPARE_PROFILE
      Timing elapsed{decode_us};
#endif
      return decode();
    }();
    for (const auto& [key,points]:result) events+=points.size();
    if (events>32*MidiWriteSession::event_limit)
      throw Error("HANDLE_LIMIT","MIDI preparation trace limit reached");
    windows.push_back({begin,end,lanes,pairs,signature,std::make_shared<const MidiCurveTraces>(std::move(result))});
    ++cursor;
    ++work;
    return *windows.back().traces;
  }
};

using MidiCurveDecoder=std::unique_ptr<PCM_source,decltype(sdk_PCM_Source_Destroy)>;
void load_midi_curve_decoder(MidiCurveDecoder& decoder,decltype(sdk_PCM_Source_CreateFromType) create,
                            MidiCurveState& state,MidiCurvePreparation* preparation) {
#ifdef REAWEB_CC_PREPARE_PROFILE
  const auto created=MidiCurvePreparation::Timing::Clock::now();
#endif
  decoder.reset(create("MIDI"));
#ifdef REAWEB_CC_PREPARE_PROFILE
  const auto loading=MidiCurvePreparation::Timing::Clock::now();
  if (preparation) preparation->decoder_create_us+=std::chrono::duration<double,std::micro>(loading-created).count();
#endif
  state.rewind();
  if (!decoder || decoder->LoadState("<SOURCE MIDI",&state)!=0)
    throw Error("NATIVE_UNAVAILABLE","Host could not load an isolated editable MIDI curve");
  if (preparation) {
    ++preparation->decoder_loads;
#ifdef REAWEB_CC_PREPARE_PROFILE
    preparation->decoder_load_us+=std::chrono::duration<double,std::micro>(
      MidiCurvePreparation::Timing::Clock::now()-loading).count();
#endif
  }
}

void append_curve_state_point(MidiCurveState& state,int& previous,int tick,int status,int cc,int value,
                              const float* tension) {
  char line[80];
  std::snprintf(line,sizeof(line),"E %d %02x %02x %02x",tick-previous,
    static_cast<unsigned>(status),static_cast<unsigned>(cc),static_cast<unsigned>(value));
  state.lines.emplace_back(line);
  previous=tick;
  if (tension) {
    const auto scaled=static_cast<int>(std::lround(*tension*10000));
    const auto magnitude=std::abs(scaled);
    std::snprintf(line,sizeof(line),"ENV 5 0 %s%d.%04d",scaled<0 ? "-" : "",magnitude/10000,magnitude%10000);
    state.lines.emplace_back(line);
  }
}

MidiCurveTraces decode_midi_curve_state(NativeTask& task,PCM_source& source,
                                                   MIDI_eventlist& events,int begin,int end,const std::set<int>& lanes,
                                                   const std::set<int>& pairs,MidiCurvePreparation* preparation,bool reference=false) {
  constexpr int rate=48000,frames=midi_curve_block_frames;
  MidiCurveTraces traces;
  for (int key:lanes) traces.emplace(key,MidiCurveTrace{});
  std::array<ReaSample,frames*2> audio{};
  std::size_t count=0;
  for (int frame=begin;frame<end;frame+=frames) {
    task.check();
    events.Empty();
    PCM_source_transfer_t block{};
    block.time_s=block.absolute_time_s=static_cast<double>(frame)/rate;
    block.force_bpm=120;
    block.samplerate=rate;
    block.nch=2;
    block.samples=audio.data();
    block.length=std::min(frames,end-frame);
    block.midi_events=&events;
#ifdef REAWEB_CC_PREPARE_PROFILE
    const auto reading=MidiCurvePreparation::Timing::Clock::now();
#endif
    source.GetSamples(&block);
    if (reference && preparation) ++preparation->reference_reads;
#ifdef REAWEB_CC_PREPARE_PROFILE
    if (preparation) preparation->decoder_samples_us+=std::chrono::duration<double,std::micro>(
      MidiCurvePreparation::Timing::Clock::now()-reading).count();
#endif
    std::map<int,std::pair<int,int>> high_bytes;
    for (int cursor=0;cursor<events.GetSize();) {
      const auto* event=events.EnumItems(&cursor);
      if (!event) break;
      if (event->size!=3 || (event->midi_message[0]&0xf0)!=0xb0) continue;
      const int cc=event->midi_message[1],key=(event->midi_message[0]&15)*128+cc;
      const bool low=cc>=32 && cc<64 && pairs.count(key-32);
      const auto found=traces.find(low ? key-32 : key);
      if (found==traces.end()) continue;
      auto& trace=found->second;
      const int at=frame+event->frame_offset;
      int value=event->midi_message[2];
      if (event->frame_offset<0 || event->frame_offset>=block.length || value>=128 ||
          (!trace.empty() && at<trace.back().first))
        throw Error("NATIVE_RESULT","Invalid isolated MIDI controller trace");
      if (!low && pairs.count(key)) {
        if (!high_bytes.emplace(key,std::pair{at,value}).second)
          throw Error("NATIVE_UNAVAILABLE","Host did not emit a complete 14-bit CC pair");
        continue;
      }
      if (low) {
        const auto msb=high_bytes.find(key-32);
        if (msb==high_bytes.end() || msb->second.first!=at)
          throw Error("NATIVE_UNAVAILABLE","Host did not emit ordered 14-bit CC bytes at the same sample");
        value|=msb->second.second<<7;
        high_bytes.erase(msb);
      }
      if (++count>MidiWriteSession::event_limit) throw Error("HANDLE_LIMIT","Editable CC trace event limit reached");
      trace.emplace_back(at,value);
    }
    if (!high_bytes.empty()) throw Error("NATIVE_UNAVAILABLE","Host emitted a 14-bit CC MSB without its LSB");
  }
  return traces;
}

void fit_midi_cc_lane(NativeTask& task,const MidiWriteSession& session,const MidiCycleMap& map,
                      PCM_source& source,std::vector<MidiMergeEvent>& controls,int& order,
                       int key,const MidiCurveWrite& write,std::vector<MidiCurveCheck>& checks,
                       const std::set<int>& reference_lanes,const std::set<int>& reference_pairs) {
  const int status=0xb0|(key/128),cc=key%128;
  std::vector<std::size_t> lane,low_lane;
  for (std::size_t index=0;index<controls.size();++index) {
    const auto& point=controls[index];
    if (point.status()!=status) continue;
    const auto controller=static_cast<unsigned char>(point.message[1]);
    if (controller==cc+32 && write.paired) low_lane.push_back(index);
    if (controller==cc) lane.push_back(index);
  }
  if (write.paired && lane.size()!=low_lane.size())
    invalid("Editable 14-bit CC fitting requires complete source anchors");
  if (!write.paired && session.cc_tolerance_value>127)
    invalid("7-bit CC value tolerance must be at most 127");
  if (lane.size()<2) invalid("Editable CC fitting requires existing curve anchors");
  const auto& original_first=controls[lane.front()];
  const auto& original_last=controls[lane.back()];
  const auto cycle_end=static_cast<int>(map.ticks);
  const bool anchored_edges=session.editable_cc_seam && original_first.tick==0 && original_last.tick==cycle_end-1;
  const bool reset_head=session.editable_cc_seam_reset && write.ranges.front().first==0;
  if (reset_head && !write.values.count(0))
    invalid("An explicit CC seam reset requires a value at PPQ zero");
  const bool explicit_tail=session.editable_cc_seam_tail && write.ranges.back().second==cycle_end;
  if (explicit_tail && !write.values.count(cycle_end-1)) invalid("An explicit CC tail requires a value at the final source tick");
  const bool replace_head=reset_head || (anchored_edges && write.ranges.front().first==0 && write.values.count(0));
  const bool replace_tail=explicit_tail || (anchored_edges && write.ranges.back().second==cycle_end && write.values.count(cycle_end-1));
  if ((!replace_head && original_first.tick>=write.ranges.front().first-1) ||
      (!replace_tail && original_last.tick<=write.ranges.back().second) ||
      (original_last.flags&0xf2)!=0)
    invalid("Editable CC fitting requires known source anchors on both sides of the write");
  struct Knot {
    int tick,value;
    float tension=0;
    bool shaped=false,adaptive=false;
    std::size_t original=std::numeric_limits<std::size_t>::max();
    std::size_t original_low=std::numeric_limits<std::size_t>::max();
  };
  std::vector<Knot> source_knots;
  int previous_tick=-1;
  const MidiMergeEvent* curve_prototype=nullptr;
  for (std::size_t i=0;i<lane.size();++i) {
    const auto index=lane[i];
    const auto& point=controls[index];
    const auto flags=point.flags&0xf2;
    Knot knot{point.tick,static_cast<unsigned char>(point.message[2])};
    knot.original=index;
    if (write.paired) {
      const auto& low=controls[low_lane[i]];
      if (low_lane[i]<=index || low.tick!=point.tick || (low.flags&0xf2)!=0 || !low.curve.empty())
        invalid("Editable 14-bit CC anchors require ordered MSB and LSB, with shape only on the MSB");
      knot.original_low=low_lane[i];
      knot.value=(knot.value<<7)|static_cast<unsigned char>(low.message[2]);
    }
    if (point.tick<=previous_tick || (flags!=0 && flags!=0x50))
      invalid("Editable CC fitting requires unique active square or Bézier anchors");
    previous_tick=point.tick;
    if (flags==0x50) {
      if (point.curve.size()!=12 || point.curve[7]!=0)
        invalid("Editable CC fitting requires stock Bézier tension metadata");
      std::memcpy(&knot.tension,point.curve.data()+8,sizeof(knot.tension));
      if (!std::isfinite(knot.tension) || std::abs(knot.tension)>1)
        invalid("Invalid original Bézier tension");
      knot.shaped=true;
      if (!curve_prototype) curve_prototype=&point;
    }
    source_knots.push_back(knot);
  }
  if (!curve_prototype) invalid("Editable CC fitting requires an active Bézier curve");
  constexpr int rate=48000;
  const double ticks_per_frame=2*map.ticks_per_qn/rate;
  const auto resolution=std::round(map.ticks_per_qn);
  if (!(ticks_per_frame>0 && ticks_per_frame<=1) || std::abs(map.ticks_per_qn-resolution)>1e-7)
    invalid("Editable CC fitting requires an integral source PPQ resolution");
  const auto end_frame=[&](int tick) {return std::ceil(std::min(static_cast<double>(tick)+2,map.ticks)/ticks_per_frame);};
  const auto begin_frame=[&](int tick) {
    return std::max(0.0,std::floor(tick/ticks_per_frame/midi_curve_block_frames)-1)*midi_curve_block_frames;
  };
  struct FitWindow { MidiCurveCheck expected; MidiCurveTrace original; std::size_t anchors{}; int join=-1; };
  std::vector<FitWindow> windows;
  std::vector<std::pair<double,double>> ranges;
  const auto add_window=[&](double begin,double end) {
    if (end>INT32_MAX-midi_curve_block_frames) invalid("Editable CC trace exceeds the source frame range");
    if (!ranges.empty() && begin<=ranges.back().second) ranges.back().second=std::max(end,ranges.back().second);
    else ranges.emplace_back(begin,end);
  };
  const double end=end_frame(explicit_tail ? cycle_end-1 : original_last.tick);
  const double begin=end>16*rate ? begin_frame(original_first.tick) : 0;
  if (end-begin<=16*rate && !reset_head) add_window(begin,end);
  else for (const auto& [left,right]:write.ranges) {
    const auto first=std::lower_bound(source_knots.begin(),source_knots.end(),left-1,
      [](const Knot& knot,int tick){return knot.tick<tick;});
    const auto last=std::upper_bound(source_knots.begin(),source_knots.end(),right,
      [](int tick,const Knot& knot){return tick<knot.tick;});
    add_window(left==0 ? 0 : begin_frame((first==source_knots.begin() ? first : std::prev(first))->tick),
      end_frame(explicit_tail && right==cycle_end ? cycle_end-1 : (last==source_knots.end() ? std::prev(last) : last)->tick));
  }
  const std::size_t lane_frame_budget=static_cast<std::size_t>(session.cc_verification_seconds)*rate;
  constexpr std::size_t lane_anchor_budget=768;
  std::size_t lane_frames=0;
  const auto verify_window=[&](int begin,int end,int join=-1) {
    lane_frames+=end-begin;
    if (lane_frames>lane_frame_budget) invalid("Editable CC verification exceeds the cumulative lane frame budget");
    windows.push_back({{{},begin,end},{},0,join});
  };
  for (auto [start,finish]:ranges) {
    while (finish-start>16*rate) {
      task.check();
      auto cut=std::find_if(source_knots.rbegin(),source_knots.rend(),[&](const Knot& knot) {
        const auto left=begin_frame(knot.tick),right=end_frame(knot.tick);
        if (left<=start || right>start+16*rate || right>=finish) return false;
        return std::none_of(write.ranges.begin(),write.ranges.end(),[&](const auto& edit) {
          return left<edit.second/ticks_per_frame && edit.first/ticks_per_frame<right;
        });
      });
      if (cut==source_knots.rend()) invalid("The affected editable CC segments need a retained anchor within sixteen seconds at 120 BPM");
      const auto right=static_cast<int>(end_frame(cut->tick));
      verify_window(static_cast<int>(start),right,right-1);
      start=begin_frame(cut->tick);
    }
    verify_window(static_cast<int>(start),static_cast<int>(finish));
  }
  const auto create=reinterpret_cast<decltype(sdk_PCM_Source_CreateFromType)>(task.host.native_function("PCM_Source_CreateFromType"));
  const auto release=reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
  const auto events_create=reinterpret_cast<decltype(sdk_MIDI_eventlist_Create)>(task.host.native_function("MIDI_eventlist_Create"));
  const auto events_release=reinterpret_cast<decltype(sdk_MIDI_eventlist_Destroy)>(task.host.native_function("MIDI_eventlist_Destroy"));
  if (!create || !release || !events_create || !events_release)
    throw Error("NATIVE_UNAVAILABLE","Host isolated MIDI decoding is unavailable");
  std::unique_ptr<MIDI_eventlist,decltype(events_release)> events(events_create(),events_release);
  if (!events) throw Error("NATIVE_RESOURCE","Could not create an independent MIDI event list");
  const std::set<int> decoded_lane{key};
  const auto decoded_pairs=write.paired ? decoded_lane : std::set<int>{};
  const auto decode=[&](const MidiCurveCheck& window,const std::vector<std::string>* state,auto&& get_decoder) -> MidiCurveTrace {
    auto* preparation=session.preparation.get();
    const auto range=std::pair{window.begin,window.end};
#ifndef REAWEB_CC_UNSHARE_REFERENCE
    if (!state && preparation && reference_lanes.size()>1 && !preparation->unshared_references.count(range)) {
      try {
        const auto shared=[&] {
          try {
            auto result=decode_midi_curve_state(task,*get_decoder(),*events,window.begin,window.end,
              reference_lanes,reference_pairs,preparation,true);
            std::size_t points=preparation->events;
            for (const auto& [lane,trace]:result) points+=trace.size();
            if (points>32*MidiWriteSession::event_limit) throw MidiCurvePreparation::UnsharedReference{};
            return result;
          } catch (const Error& error) {
            if (error.code=="NATIVE_RESULT" || error.code=="NATIVE_UNAVAILABLE" || error.code=="HANDLE_LIMIT")
              throw MidiCurvePreparation::UnsharedReference{};
            throw;
          }
        };
        return preparation->trace(task,window.begin,window.end,reference_lanes,reference_pairs,nullptr,shared).at(key);
      } catch (const MidiCurvePreparation::UnsharedReference&) {
        preparation->unshared_references.insert(range);
        ++preparation->work;
      }
    }
#endif
    const auto read=[&] {
      return decode_midi_curve_state(task,*get_decoder(),*events,window.begin,window.end,decoded_lane,decoded_pairs,
        preparation,!state);
    };
    if (preparation)
      return preparation->trace(task,window.begin,window.end,decoded_lane,decoded_pairs,state,read).at(key);
    return std::move(read().at(key));
  };
  for (auto& window:windows) {
    window.original=decode(window.expected,nullptr,[&] {
      auto* copy=source.Duplicate();
      if (!copy || copy==&source) throw Error("NATIVE_RESOURCE","Could not create an independent MIDI decoder");
      return std::unique_ptr<PCM_source,decltype(release)>(copy,release);
    });
  }
  const auto state_at=[](const MidiCurveTrace& trace,int frame) {
    const auto after=std::upper_bound(trace.begin(),trace.end(),frame,
      [](int at,const auto& point){return at<point.first;});
    return after==trace.begin() ? -1 : std::prev(after)->second;
  };
  const auto stable_join=[&](const MidiCurveTrace& left,const MidiCurveTrace& right,int at) {
    const auto level=state_at(left,at);
    return level>=0 && level==state_at(right,at);
  };
  for (std::size_t i=0;i+1<windows.size();++i) if (windows[i].join>=0 &&
      !stable_join(windows[i].original,windows[i+1].original,windows[i].join))
    invalid("The original editable CC curve cannot be verified at a retained anchor");
  const auto& first=source_knots.front();
  const auto& last=source_knots.back();
  const auto frame_at=[&](int tick){return static_cast<int>(std::round(std::min(tick/ticks_per_frame,static_cast<double>(windows.back().expected.end))));};
  const auto original_at=[&](int tick) {
    const auto frame=frame_at(tick);
    const auto window=std::find_if(windows.begin(),windows.end(),[&](const auto& candidate) {
      return frame>=candidate.expected.begin && frame<candidate.expected.end;
    });
    return window==windows.end() ? -1 : state_at(window->original,frame);
  };
  const auto decode_knots=[&](const std::vector<Knot>& knots) {
    MidiCurveState state;
    state.lines={"HASDATA 1 "+std::to_string(static_cast<int>(resolution))+" QN","CCINTERP 32"};
    int previous=0;
    for (const auto& knot:knots) {
      append_curve_state_point(state,previous,knot.tick,status,cc,write.paired ? knot.value>>7 : knot.value,
        knot.shaped ? &knot.tension : nullptr);
      if (write.paired) append_curve_state_point(state,previous,knot.tick,status,cc+32,knot.value&127,nullptr);
    }
    state.lines.push_back("E "+std::to_string(static_cast<int>(map.ticks)-previous)+" b0 7b 00");
    state.lines.push_back(">");
    std::vector<MidiCurveTrace> traces;
    MidiCurveDecoder scratch(nullptr,release);
    for (const auto& window:windows) {
      traces.push_back(decode(window.expected,&state.lines,[&] {
        if (!scratch || !session.preparation) {
          load_midi_curve_decoder(scratch,create,state,session.preparation.get());
          if (!scratch->GetType() || std::strcmp(scratch->GetType(),"MIDI"))
            throw Error("NATIVE_UNAVAILABLE","Host could not load an isolated editable MIDI curve");
        }
        return scratch.get();
      }));
    }
    return traces;
  };
  const auto original_fit=decode_knots(source_knots);
  for (std::size_t i=0;i<windows.size();++i)
    if (windows[i].original.empty() || windows[i].original!=original_fit[i])
      throw Error("NATIVE_UNAVAILABLE","The isolated curve decoder did not reproduce the source");
  const auto retain=[&](int low,int high) {
    std::vector<Knot> part;
    auto next=std::lower_bound(source_knots.begin(),source_knots.end(),low,
      [](const auto& knot,int tick){return knot.tick<tick;});
    if (next->tick!=low) {
      const auto& prior=*std::prev(next);
      const auto value=original_at(low);
      if (value<0) invalid("Unknown original curve state at the MIDI boundary");
      part.push_back({low,value,prior.tension,prior.shaped,prior.shaped});
    }
    for (;next!=source_knots.end() && next->tick<=high;++next) part.push_back(*next);
    if (part.back().tick<high) {
      const auto value=original_at(high);
      if (value<0) invalid("Unknown original curve state at the MIDI boundary");
      part.back().adaptive=part.back().shaped;
      part.push_back({high,value});
    }
    part.back().shaped=part.back().adaptive=false;
    return part;
  };
  struct RetainedPart {std::vector<Knot> knots; int end;};
  std::vector<RetainedPart> parts;
  int retained_start=first.tick;
  for (const auto& [left,right]:write.ranges) {
    if (retained_start<left) parts.push_back({retain(retained_start,left-1),left});
    retained_start=std::max(right,first.tick);
  }
  if (!replace_tail) parts.push_back({retain(retained_start,last.tick),static_cast<int>(std::min<long long>(cycle_end,1LL*last.tick+2))});
  if (parts.empty()) invalid("Editable CC seam replacement must preserve an interior source range");
  std::vector<Knot> fitted;
  const auto maximum_points=static_cast<std::size_t>(session.cc_fit_anchors);
  std::size_t fitted_anchors=0;
  for (auto& window:windows) {
    for (const auto& part:parts) for (const auto& knot:part.knots) {
      const auto frame=knot.tick/ticks_per_frame;
      if (frame>=window.expected.begin && frame<window.expected.end) ++window.anchors;
    }
    if (window.anchors>maximum_points) invalid("Editable Bézier fit exceeds the point budget");
    fitted_anchors+=window.anchors;
  }
  if (fitted_anchors>lane_anchor_budget) invalid("Editable CC verification exceeds the cumulative lane anchor budget");
  const auto round_tension=[](double value){return static_cast<float>(std::round(value*10000)/10000);};
  for (;;) {
    fitted.clear();
    auto input=write.values.begin();
    for (const auto& retained:parts) {
      const auto& part=retained.knots;
      while (input!=write.values.end() && input->first<part.front().tick) {
        fitted.push_back({input->first,input->second,0,false});
        ++input;
      }
      fitted.insert(fitted.end(),part.begin(),part.end());
    }
    for (;input!=write.values.end();++input) fitted.push_back({input->first,input->second,0,false});
    auto traces=decode_knots(fitted);
    bool valid=true,split=false;
    int max_value_error=0;
    double max_tick_error=0;
    int missing=0;
    for (std::size_t i=0;i<windows.size();++i) {
      auto& window=windows[i];
      const auto& golden=window.original;
      const auto& actual=traces[i];
      for (auto& retained:parts) {
        auto& points=retained.knots;
        const auto low=std::max(window.expected.begin,frame_at(points.front().tick));
        const auto high=std::min(window.expected.end,frame_at(retained.end));
        if (low>=high) continue;
        struct Deviation { int frame,value; double error; };
        std::vector<Deviation> timing,levels;
        std::map<int,std::vector<int>> at_level;
        for (const auto& [frame,value]:actual) if (frame>=low && frame<high) at_level[value].push_back(frame);
        for (const auto& [frame,value]:golden) if (frame>=low && frame<high) {
          auto error=std::numeric_limits<double>::infinity();
          if (const auto matches=at_level.find(value); matches!=at_level.end()) {
            const auto& frames=matches->second;
            const auto at=std::lower_bound(frames.begin(),frames.end(),frame);
            if (at!=frames.end()) error=(*at-frame)*ticks_per_frame;
            if (at!=frames.begin()) error=std::min(error,(frame-*std::prev(at))*ticks_per_frame);
          }
          if (std::isfinite(error)) max_tick_error=std::max(max_tick_error,error);
          else ++missing;
          if (error>session.cc_tolerance_ticks+1e-7) timing.push_back({frame,value,error});
        }
        const auto check_level=[&](int frame){
          if (frame<low || frame>=high) return;
          const auto want=state_at(golden,frame),have=state_at(actual,frame);
          if (want>=0) max_value_error=std::max(max_value_error,std::abs(have-want));
          if (want>=0 && (have<0 || std::abs(have-want)>session.cc_tolerance_value))
            levels.push_back({frame,want,static_cast<double>(std::abs(have-want))});
        };
        check_level(low);
        for (const auto& point:golden) check_level(point.first);
        for (const auto& point:actual) check_level(point.first);
        if (timing.empty() && levels.empty()) continue;
        valid=false;
        if (window.anchors>=maximum_points || fitted_anchors>=lane_anchor_budget) continue;
        for (auto* deviations:{&timing,&levels}) {
          std::stable_sort(deviations->begin(),deviations->end(),[](const auto& a,const auto& b){return a.error>b.error;});
          const auto can_split=std::any_of(deviations->begin(),deviations->end(),[&](const auto& error){
            const auto tick=static_cast<int>(std::lround(error.frame*ticks_per_frame));
            auto next=std::upper_bound(points.begin(),points.end(),tick,[](int at,const Knot& point){return at<point.tick;});
            if (next==points.begin() || next==points.end() || std::prev(next)->tick==tick) return false;
            auto& prior=*std::prev(next);
            if (!prior.adaptive) return false;
            const auto fraction=static_cast<double>(tick-prior.tick)/(next->tick-prior.tick);
            const auto remaining=round_tension(prior.tension*(1-fraction));
            prior.tension=round_tension(prior.tension*fraction);
            points.insert(next,{tick,error.value,remaining,true,true});
            ++window.anchors;
            ++fitted_anchors;
            return true;
          });
          if (can_split) { split=true; break; }
        }
      }
      if (split) break;
    }
    if (valid) {
      for (std::size_t i=0;i+1<windows.size();++i) if (windows[i].join>=0 &&
          !stable_join(traces[i],traces[i+1],windows[i].join))
        invalid("Retained editable CC windows disagree at the shared anchor");
      for (std::size_t i=0;i<windows.size();++i) {
        windows[i].expected.trace=std::move(traces[i]);
        checks.push_back(std::move(windows[i].expected));
      }
      break;
    }
    if (!split) invalid("Editable Bézier fit cannot satisfy the value and tick tolerances (value error "+
      std::to_string(max_value_error)+", tick error "+std::to_string(max_tick_error)+
      ", missing transitions "+std::to_string(missing)+")");
  }
  const auto prototype=*curve_prototype;
  const auto set_knot=[&](MidiMergeEvent& event,const Knot& knot){
    event.tick=knot.tick;
    event.flags=(event.flags&0x0f)|(knot.shaped ? 0x50 : 0);
    event.message[2]=static_cast<char>(write.paired ? knot.value>>7 : knot.value);
    if (knot.shaped && event.curve.empty()) event.curve=prototype.curve;
    if (!knot.shaped) event.curve.clear();
    if (knot.shaped) std::memcpy(event.curve.data()+8,&knot.tension,sizeof(knot.tension));
  };
  std::vector<MidiMergeEvent> updated;
  for (const auto& point:fitted) {
    auto event=point.original<controls.size() ? controls[point.original] : prototype;
    if (point.original>=controls.size()) {
      event.flags=event.curve_flags=0;
      event.order=order++;
    }
    set_knot(event,point);
    const auto high_order=event.order;
    updated.push_back(std::move(event));
    if (write.paired) {
      auto low=point.original_low<controls.size() ? controls[point.original_low] : prototype;
      if (point.original_low>=controls.size()) {
        low.flags=low.curve_flags=0;
        low.order=std::max(order,high_order+1);
        order=low.order+1;
      }
      low.tick=point.tick;
      low.message[1]=static_cast<char>(cc+32);
      low.message[2]=static_cast<char>(point.value&127);
      low.curve.clear();
      updated.push_back(std::move(low));
    }
  }
  controls.erase(std::remove_if(controls.begin(),controls.end(),[&](const auto& event){
    return event.key()==key || (write.paired && event.key()==key+32);
  }),
    controls.end());
  controls.insert(controls.end(),std::make_move_iterator(updated.begin()),std::make_move_iterator(updated.end()));
}

void fit_midi_cc_boundaries(NativeTask& task,const MidiWriteSession& session,const MidiCycleMap& map,
                           PCM_source& source,std::vector<MidiMergeEvent>& controls,int& order) {
  double earliest=session.blocks.front().time;
  for (const auto& block:session.blocks) {
    earliest=std::min(earliest,block.time);
    for (const auto& range:block.cc_ranges) earliest=std::min(earliest,range.time);
  }
  const auto first_cycle=map.beginning(map.ppq(earliest));
  std::map<int,MidiCurveWrite> lanes;
  std::map<int,std::array<std::vector<std::pair<int,int>>,2>> cycle_ranges;
  std::set<int> pairs;
  const auto mark_pair=[&](int key) {
    const auto cc=key%128;
    if (cc>32 && cc<64 && cc!=38) pairs.insert(key-32);
  };
  for (const auto& event:controls) mark_pair(event.key());
  const auto mark_block_pairs=[&](const MidiWriteSession::Block& block) {
    for (const auto& event:block.events) if ((event.midi_message[0]&0xf0)==0xb0)
      mark_pair((event.midi_message[0]&15)*128+event.midi_message[1]);
  };
  for (const auto& block:session.blocks) {
    mark_block_pairs(block);
    for (const auto& range:block.cc_ranges) mark_block_pairs(range);
  }
  const auto apply_range=[&](const MidiWriteSession::Block& block,double cycle,int left,int right,auto first,auto end) {
    if (!session.editable_cc_cross_cycle && cycle!=first_cycle && cycle!=first_cycle+map.ticks)
      invalid("Editable CC writes require at most two adjacent source cycles");
    std::set<int> touched;
    std::map<int,std::pair<int,int>> pending;
    for (auto input=first;input!=end;++input) {
      const auto& event=*input;
      if (session.subframe_cycles && event.is_note()) continue;
      const auto status=event.midi_message[0],cc=event.midi_message[1];
      const auto raw_key=(status&15)*128+cc;
      const bool low=cc>32 && cc<64 && pairs.count(raw_key-32);
      const int key=low ? raw_key-32 : raw_key, controller=key%128;
      if ((status&0xf0)!=0xb0 || !(session.mode&(1<<(status&15))) ||
          !((controller>0 && controller<32 && controller!=6)||(controller>=70 && controller<=79)||
            (controller>=91 && controller<=95)))
        invalid("Editable CC fitting accepts independent 7-bit controllers and complete 14-bit pairs");
      auto& lane=lanes[key];
      lane.paired=pairs.count(key)!=0;
      if (touched.insert(key).second) {
        if (!session.editable_cc_cross_cycle) {
          auto& ranges=cycle_ranges[key];
          const auto index=cycle==first_cycle ? 0 : 1;
          const auto& other=ranges[1-index];
          if (std::any_of(other.begin(),other.end(),[&](const auto& range){
            return left<range.second && range.first<right;
          })) invalid("Editable CC writes in adjacent cycles must use disjoint source ranges per controller");
          ranges[index].emplace_back(left,right);
        }
        lane.ranges.emplace_back(left,right);
        lane.values.erase(lane.values.lower_bound(left),lane.values.lower_bound(right));
      }
      const auto at=static_cast<int>(std::lround(map.ppq(block.time+static_cast<double>(event.frame_offset)/session.rate)-cycle));
      if (at<left || at>=right)
        invalid("Editable CC fitting requires in-range controller points");
      int value=event.midi_message[2];
      if (lane.paired && !low) {
        if (!pending.emplace(key,std::pair{event.frame_offset,value}).second)
          invalid("Editable CC fitting requires each 14-bit MSB followed by its LSB");
        continue;
      }
      if (low) {
        const auto msb=pending.find(key);
        if (msb==pending.end() || msb->second.first!=event.frame_offset)
          invalid("Editable CC fitting requires MSB then LSB at the same frame in one block");
        value|=msb->second.second<<7;
        pending.erase(msb);
      }
      if (!lane.values.emplace(at,value).second)
        invalid("Editable CC fitting requires distinct in-range controller points");
    }
    if (!pending.empty()) invalid("Editable CC fitting does not accept an MSB without its LSB");
  };
  std::size_t coverage_count=0;
  const auto process_block=[&](const MidiWriteSession::Block& block) {
    const auto at_frame=[&](int frame) {return map.ppq(block.time+static_cast<double>(frame)/session.rate);};
    auto boundary=block.cc_cuts.begin();
    auto event=block.events.begin();
    double begin=at_frame(0);
    for (int first=0;first<block.frames;) {
      task.check();
      if (++coverage_count>MidiWriteSession::event_limit) throw Error("HANDLE_LIMIT","Too many editable CC source ranges");
      const auto logical_end=boundary==block.cc_cuts.end() ? block.frames : *boundary;
      const auto end=at_frame(logical_end);
      if (!(begin>=0 && end>begin && end<=INT32_MAX)) invalid("MIDI CC write is outside the supported source ticks");
      const auto cycle=map.beginning(begin),seam=cycle+map.ticks;
      int limit=logical_end;
      double end_tick=end;
      if (end>seam+map.tolerance) {
        const auto frame=(map.to_time(session.take,seam)-block.time)*session.rate;
        if (!(frame>first-1 && frame<logical_end))
          throw Error("NATIVE_UNAVAILABLE","The host did not locate the editable CC cycle boundary");
        limit=static_cast<int>(std::ceil(frame-1e-6));
        if (limit<=first || limit>logical_end || !(at_frame(limit-1)<seam+map.tolerance) ||
            !(at_frame(limit)+map.tolerance>=seam))
          invalid("MIDI source cycle has no distinct CC write frame range");
        end_tick=seam;
      }
      const auto [left,right]=midi_merge_ticks(begin,end_tick,map,cycle);
      const auto last=std::lower_bound(event,block.events.end(),limit,
        [](const auto& input,int offset){return input.frame_offset<offset;});
      apply_range(block,cycle,left,right,event,last);
      event=last;
      first=limit;
      begin=limit==logical_end ? end : end_tick;
      if (boundary!=block.cc_cuts.end() && first==*boundary) ++boundary;
    }
  };
  for (const auto& block:session.blocks) {
    process_block(block);
    for (const auto& range:block.cc_ranges) process_block(range);
  }
  if (lanes.empty()) {
    if (session.subframe_cycles) return;
    invalid("Editable CC fitting requires controller data");
  }
  std::map<int,std::vector<MidiCurveCheck>> local_checks;
  std::map<int,const std::vector<MidiCurveCheck>*> expected;
  std::set<int> reference_lanes,reference_pairs;
  for (const auto& [key,lane]:lanes) {
    reference_lanes.insert(key);
    if (lane.paired) reference_pairs.insert(key);
  }
  for (auto& [key,lane]:lanes) {
    std::sort(lane.ranges.begin(),lane.ranges.end());
    std::vector<std::pair<int,int>> merged;
    for (const auto& range:lane.ranges) {
      if (merged.empty() || merged.back().second<range.first) merged.push_back(range);
      else merged.back().second=std::max(merged.back().second,range.second);
    }
    lane.ranges=std::move(merged);
    auto& checks=local_checks[key];
    expected[key]=&checks;
    auto* preparation=session.preparation.get();
    if (!preparation) fit_midi_cc_lane(task,session,map,source,controls,order,key,lane,checks,reference_lanes,reference_pairs);
    else if (const auto it=preparation->completed_lanes.find(key); it!=preparation->completed_lanes.end()) {
#ifdef REAWEB_CC_PREPARE_PROFILE
      MidiCurvePreparation::Timing elapsed{preparation->lane_cache_us};
#endif
      const auto& saved=it->second;
      if (preparation->cursor!=saved.first_window || order!=saved.first_order)
        throw Error("INVALID_HANDLE","MIDI preparation no longer matches the saved controller fit");
      controls.erase(std::remove_if(controls.begin(),controls.end(),[&](const auto& event) {
        return event.key()==key || (lane.paired && event.key()==key+32);
      }),controls.end());
      controls.insert(controls.end(),saved.events.begin(),saved.events.end());
#ifdef REAWEB_CC_PREPARE_PROFILE
      preparation->lane_event_copies+=saved.events.size();
#endif
      expected[key]=&saved.checks;
      preparation->cursor=saved.last_window;
      order=saved.last_order;
      ++preparation->reused_lanes;
    } else {
      const auto first_window=preparation->cursor;
      const int first_order=order;
#ifdef REAWEB_CC_PREPARE_PROFILE
      {
        MidiCurvePreparation::Timing elapsed{preparation->lane_fit_us};
        fit_midi_cc_lane(task,session,map,source,controls,order,key,lane,checks,reference_lanes,reference_pairs);
      }
      MidiCurvePreparation::Timing elapsed{preparation->lane_cache_us};
#else
      fit_midi_cc_lane(task,session,map,source,controls,order,key,lane,checks,reference_lanes,reference_pairs);
#endif
      MidiCurvePreparation::CompletedLane saved{first_window,preparation->cursor,first_order,order,{},{}};
      std::size_t bytes=0;
      for (const auto& event:controls) if (event.key()==key || (lane.paired && event.key()==key+32)) {
        bytes+=sizeof(event)+event.message.size()+event.curve.size();
        saved.events.push_back(event);
#ifdef REAWEB_CC_PREPARE_PROFILE
        ++preparation->lane_event_copies;
#endif
      }
      for (const auto& check:checks) bytes+=sizeof(check)+check.trace.size()*sizeof(MidiCurveTrace::value_type);
      if (preparation->lane_cache_bytes+bytes<=native_bulk_buffer_capacity) {
        saved.checks=std::move(checks);
        expected[key]=&preparation->completed_lanes.emplace(key,std::move(saved)).first->second.checks;
        preparation->lane_cache_bytes+=bytes;
      }
    }
    if (controls.size()>MidiWriteSession::event_limit) throw Error("HANDLE_LIMIT","Editable CC fit event limit reached");
  }
  if (lanes.size()==1) return;
  const auto create=reinterpret_cast<decltype(sdk_PCM_Source_CreateFromType)>(task.host.native_function("PCM_Source_CreateFromType"));
  const auto release=reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
  const auto events_create=reinterpret_cast<decltype(sdk_MIDI_eventlist_Create)>(task.host.native_function("MIDI_eventlist_Create"));
  const auto events_release=reinterpret_cast<decltype(sdk_MIDI_eventlist_Destroy)>(task.host.native_function("MIDI_eventlist_Destroy"));
  std::unique_ptr<MIDI_eventlist,decltype(events_release)> events(events_create(),events_release);
  if (!events) throw Error("NATIVE_RESOURCE","Could not create a combined editable MIDI event list");
  MidiCurveState state;
  state.lines={"HASDATA 1 "+std::to_string(static_cast<int>(std::lround(map.ticks_per_qn)))+" QN","CCINTERP 32"};
  std::vector<const MidiMergeEvent*> points;
  for (const auto& event:controls) {
    const auto key=event.key();
    if (lanes.count(key) || ((key%128)>32 && (key%128)<64 && lanes.count(key-32) && lanes.at(key-32).paired))
      points.push_back(&event);
  }
  std::stable_sort(points.begin(),points.end(),[](auto a,auto b){return a->tick<b->tick;});
  int previous=0;
  for (const auto* point:points) {
    float tension=0;
    const bool shaped=!point->curve.empty();
    if (shaped) std::memcpy(&tension,point->curve.data()+8,sizeof(tension));
    append_curve_state_point(state,previous,point->tick,point->status(),static_cast<unsigned char>(point->message[1]),
      static_cast<unsigned char>(point->message[2]),shaped ? &tension : nullptr);
  }
  state.lines.push_back("E "+std::to_string(static_cast<int>(map.ticks)-previous)+" b0 7b 00");
  state.lines.push_back(">");
  std::map<std::pair<int,int>,std::map<int,const MidiCurveTrace*>> windows;
  for (const auto& [key,references]:expected) for (const auto& reference:*references)
    windows[{reference.begin,reference.end}][key]=&reference.trace;
  MidiCurveDecoder scratch(nullptr,release);
  for (const auto& [range,references]:windows) {
    std::set<int> keys;
    for (const auto& reference:references) keys.insert(reference.first);
    const auto read=[&] {
      if (!scratch || !session.preparation)
        load_midi_curve_decoder(scratch,create,state,session.preparation.get());
      return decode_midi_curve_state(task,*scratch,*events,range.first,range.second,keys,pairs,session.preparation.get());
    };
    const auto temporary=session.preparation ? MidiCurveTraces{} : read();
    const auto& combined=session.preparation ?
      session.preparation->trace(task,range.first,range.second,keys,pairs,&state.lines,read) : temporary;
    for (const auto& [key,reference]:references)
      if (combined.at(key)!=*reference)
        throw Error("NATIVE_UNAVAILABLE","Combined editable CC decoding differs from the individual fits");
  }
}

void sample_midi_cc_boundaries(NativeTask& task,const MidiWriteSession& session,const MidiCycleMap& map,
                              PCM_source& source,std::vector<MidiMergeEvent>& controls,int& order) {
  std::array<std::vector<std::size_t>,2048> lanes;
  for (std::size_t index=0;index<controls.size();++index) lanes[controls[index].key()].push_back(index);
  std::vector<int> next_point(controls.size(),-1);
  std::array<bool,2048> sample_lane{};
  for (const auto& block:session.blocks) {
    task.check();
    const auto cycle=map.beginning(map.ppq(block.time));
    const auto [left,right]=midi_merge_range(block,map,session.rate,cycle);
    std::array<bool,2048> written{};
    for (const auto& event:block.events) if ((event.midi_message[0]&0xf0)==0xb0)
      written[(event.midi_message[0]&15)*128+event.midi_message[1]]=true;
    for (std::size_t key=0;key<lanes.size();++key) {
      if (!written[key]) continue;
      const auto cc=key%128;
      if (!((cc>0 && cc<32 && cc!=6 && lanes[key+32].empty() && !written[key+32]) ||
            (cc>=70 && cc<=79) || (cc>=91 && cc<=95))) continue;
      const auto& points=lanes[key];
      for (const int boundary:{left,right}) {
        const auto next=std::lower_bound(points.begin(),points.end(),boundary,
          [&](auto index,int tick){return controls[index].tick<tick;});
        if (next==points.begin() || next==points.end() || (boundary==right && controls[*next].tick==right)) continue;
        const auto prior=*std::prev(next);
        const auto shape=controls[prior].flags&0xf0;
        if (!shape) continue;
        if (((controls[prior].flags|controls[*next].flags)&2) ||
            (shape!=0x10 && (shape!=0x50 || controls[prior].curve.empty())))
          invalid("CC tolerance requires an active linear or Bezier source segment");
        next_point[prior]=static_cast<int>(*next);
        sample_lane[key]=true;
      }
    }
  }
  if (std::none_of(sample_lane.begin(),sample_lane.end(),[](bool sample){return sample;})) return;
  constexpr int rate=48000,frames=480;
  const auto ticks_per_frame=2*map.ticks_per_qn/rate;
  if (session.baseline.rate!=1 || session.baseline.offset!=0 || !(ticks_per_frame>0 && ticks_per_frame<=1) ||
      map.ticks/ticks_per_frame>8*rate)
    invalid("CC tolerance requires a source of at most eight seconds at 120 BPM, without a rate or offset adjustment");
  const auto create=reinterpret_cast<decltype(sdk_MIDI_eventlist_Create)>(task.host.native_function("MIDI_eventlist_Create"));
  const auto destroy=reinterpret_cast<decltype(sdk_MIDI_eventlist_Destroy)>(task.host.native_function("MIDI_eventlist_Destroy"));
  const auto release=reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
  if (!create || !destroy || !release) throw Error("NATIVE_UNAVAILABLE","Host MIDI source sampling is unavailable");
  auto* copy=source.Duplicate();
  if (!copy || copy==&source) throw Error("NATIVE_RESOURCE","Expected an independent MIDI source decoder");
  std::unique_ptr<PCM_source,decltype(release)> decoded(copy,release);
  std::unique_ptr<MIDI_eventlist,decltype(destroy)> events(create(),destroy);
  if (!events) throw Error("NATIVE_RESOURCE","Could not create a MIDI sample event list");
  std::array<std::vector<std::pair<double,int>>,2048> trace;
  std::array<ReaSample,frames*2> audio{};
  std::size_t captured=0;
  const auto end=static_cast<int>(std::ceil(map.ticks/ticks_per_frame));
  for (int frame=0;frame<end;frame+=frames) {
    task.check();
    events->Empty();
    PCM_source_transfer_t block{};
    block.time_s=block.absolute_time_s=static_cast<double>(frame)/rate;
    block.samplerate=rate;
    block.force_bpm=120;
    block.nch=2;
    block.samples=audio.data();
    block.length=std::min(frames,end-frame);
    block.midi_events=events.get();
    decoded->GetSamples(&block);
    for (int cursor=0;cursor<events->GetSize();) {
      const auto* event=events->EnumItems(&cursor);
      if (!event) break;
      if (event->size!=3 || (event->midi_message[0]&0xf0)!=0xb0 || event->midi_message[1]>=120) continue;
      const auto key=(event->midi_message[0]&15)*128+event->midi_message[1];
      if (!sample_lane[key]) continue;
      if (event->frame_offset<0 || event->frame_offset>=block.length || event->midi_message[2]>=128)
        throw Error("NATIVE_RESULT","Host returned an invalid CC sample");
      if (++captured>MidiWriteSession::event_limit) throw Error("HANDLE_LIMIT","CC sample event limit reached");
      trace[key].emplace_back((frame+event->frame_offset)*ticks_per_frame,event->midi_message[2]);
    }
  }
  std::vector<MidiMergeEvent> points;
  for (std::size_t index=0;index<next_point.size();++index) {
    if (next_point[index]<0) continue;
    task.check();
    auto& first=controls[index];
    const auto& last=controls[static_cast<std::size_t>(next_point[index])];
    int value=static_cast<unsigned char>(first.message[2]);
    const int final=static_cast<unsigned char>(last.message[2]);
    int previous_tick=first.tick;
    bool initial=false;
    for (const auto& [tick,next]:trace[first.key()]) {
      if (tick<first.tick-ticks_per_frame-1e-7) continue;
      if (tick>=last.tick-1e-7) break;
      if (tick<=first.tick+ticks_per_frame+1e-7 && next==value) initial=true;
      if (next==value) continue;
      const auto snapped=static_cast<int>(std::round(tick));
      const auto error=std::abs(tick-snapped);
      if ((final>=static_cast<unsigned char>(first.message[2]) && (next<value || next>final)) ||
          (final<static_cast<unsigned char>(first.message[2]) && (next>value || next<final)) ||
          snapped<=previous_tick || snapped>=last.tick || error>session.cc_tolerance_ticks+1e-7 ||
          (error>1e-7 && std::abs(next-value)>session.cc_tolerance_value))
        invalid("Sampled CC segment cannot satisfy the value and tick tolerances");
      MidiMergeEvent point{snapped,0,first.message,order++};
      point.message[2]=static_cast<char>(next);
      points.push_back(std::move(point));
      previous_tick=snapped;
      value=next;
    }
    if (!initial) invalid("Host did not provide the original controller state at the sampled segment start");
    first.flags&=0x0f;
    first.curve.clear();
  }
  if (controls.size()+points.size()>MidiWriteSession::event_limit)
    throw Error("HANDLE_LIMIT","Sampled CC merge event limit reached");
  for (auto& point:points) controls.push_back(std::move(point));
}

void restore_midi_cc_boundaries(std::vector<MidiMergeEvent>& controls,std::vector<MidiMergeEvent>& incoming,
                                const std::array<bool,2048>& written,
                                int left,int right,int cycle_end,int& order,int tick_order,bool interpolate) {
  std::array<std::vector<std::size_t>,2048> lanes;
  std::array<bool,2048> present{};
  for (std::size_t index=0;index<controls.size();++index) {
    const auto key=controls[index].key();
    present[key]=true;
    if (written[key]) lanes[key].push_back(index);
  }
  const auto boundary_value=[](const MidiMergeEvent& prior,const MidiMergeEvent* next,int tick) {
    const int value=static_cast<unsigned char>(prior.message[2]);
    const int shape=prior.flags&0xf0;
    if (shape!=0 && shape!=0x10) invalid("CC boundary restore supports square and linear interpolation");
    if (!next || shape==0) return value;
    const auto span=next->tick-prior.tick;
    const auto delta=static_cast<std::int64_t>(static_cast<unsigned char>(next->message[2])-value)*(tick-prior.tick);
    if (span<=0 || delta%span) invalid("CC boundary restore needs an exactly representable MIDI value");
    return value+static_cast<int>(delta/span);
  };
  std::vector<MidiMergeEvent> additions,interpolated;
  const auto append=[&](const MidiMergeEvent& prior,int tick,int value,unsigned char shape) {
    MidiMergeEvent anchor{tick,shape,prior.message,order++,tick_order};
    anchor.message[2]=static_cast<char>(value);
    additions.push_back(std::move(anchor));
  };
  const auto paired_step=[&](std::size_t key) {
    const auto cc=key%128;
    return cc>0 && cc<32 && cc!=6 && (present[key+32] || written[key+32]);
  };
  const auto validate_pairs=[](const auto& high,const auto& low,const auto& events) {
    if (high.size()!=low.size()) invalid("CC boundary restore requires complete 14-bit pairs");
    int previous=-1;
    for (std::size_t index=0;index<high.size();++index) {
      const auto& msb=events[high[index]];
      const auto& lsb=events[low[index]];
      if (msb.tick!=lsb.tick || msb.tick<=previous || high[index]>=low[index] || msb.input_block!=lsb.input_block ||
          ((msb.flags|lsb.flags)&0xf2))
        invalid("CC boundary restore requires active square 14-bit pairs ordered MSB then LSB at the same tick");
      previous=msb.tick;
    }
  };
  const auto at_tick=[&](const auto& points,int tick) {
    return std::lower_bound(points.begin(),points.end(),tick,
      [&](auto index,int value){ return controls[index].tick<value; });
  };
  for (std::size_t key=0;key<written.size();++key) {
    if (!written[key]) continue;
    const auto cc=key%128;
    if (paired_step(key)) {
      const auto low=key+32;
      if (!written[low]) invalid("CC boundary restore requires both bytes of a 14-bit update");
      const auto& high_points=lanes[key];
      const auto& low_points=lanes[low];
      validate_pairs(high_points,low_points,controls);
      std::vector<std::size_t> new_high,new_low;
      for (std::size_t index=0;index<incoming.size();++index) if (incoming[index].control()) {
        if (incoming[index].key()==key) new_high.push_back(index);
        if (incoming[index].key()==low) new_low.push_back(index);
      }
      validate_pairs(new_high,new_low,incoming);
      if (interpolate) {
        const auto joined=[&](std::size_t index) {
          return (static_cast<unsigned char>(incoming[new_high[index]].message[2])<<7)|
            static_cast<unsigned char>(incoming[new_low[index]].message[2]);
        };
        for (std::size_t index=1;index<new_high.size();++index) {
          const auto& high=incoming[new_high[index-1]];
          const auto& low_byte=incoming[new_low[index-1]];
          const int span=incoming[new_high[index]].tick-high.tick;
          const int original=joined(index-1),change=joined(index)-original, distance=std::abs(change);
          const auto insert=[&](int delta_tick,int delta_value) {
            if (incoming.size()+interpolated.size()+2>MidiWriteSession::event_limit)
              throw Error("HANDLE_LIMIT","Interpolated CC pair event limit reached");
            const auto value=original+(change>0 ? delta_value : -delta_value);
            for (const auto* byte:{&high,&low_byte}) {
              auto copy=*byte;
              copy.tick+=delta_tick;
              copy.order=order++;
              copy.message[2]=static_cast<char>(byte==&high ? value>>7 : value&127);
              interpolated.push_back(std::move(copy));
            }
          };
          if (span<=distance) {
            for (int tick=1;tick<span;++tick)
              insert(tick,static_cast<int>((2LL*tick*distance+span)/(2LL*span)));
          } else for (int value=1;value<=distance;++value) {
            const auto tick=static_cast<int>((static_cast<std::int64_t>(span)*(2*value-1)+2*distance-1)/(2*distance));
            if (tick<span) insert(tick,value);
          }
        }
      }
      const auto next=at_tick(high_points,right);
      if (next!=high_points.end() && controls[*next].tick==right) continue;
      if (next==high_points.begin()) invalid("CC boundary restore needs a known 14-bit value at the right boundary");
      if (right==cycle_end) invalid("CC boundary restore requires an in-cycle right boundary");
      const auto& high_value=controls[*std::prev(next)];
      const auto& low_value=controls[low_points[static_cast<std::size_t>(next-high_points.begin()-1)]];
      append(high_value,right,static_cast<unsigned char>(high_value.message[2]),0);
      append(low_value,right,static_cast<unsigned char>(low_value.message[2]),0);
      continue;
    }
    if (cc>=32 && cc<64 && written[key-32] && paired_step(key-32)) continue;
    if (!((cc>0 && cc<32 && cc!=6 && !present[key+32] && !written[key+32]) ||
          (cc>=70 && cc<=79) || (cc>=91 && cc<=95)))
      invalid("CC boundary restore requires an independent continuous 7-bit controller");
    const auto& points=lanes[key];
    int previous=-1;
    for (auto pos:points) {
      const auto& point=controls[pos];
      if (point.tick==previous || (point.flags&2)) invalid("CC boundary restore requires unambiguous active points");
      previous=point.tick;
    }
    const auto left_next=at_tick(points,left),right_next=at_tick(points,right);
    if (right_next==points.begin() && (right_next==points.end() || controls[*right_next].tick!=right))
      invalid("CC boundary restore needs a known controller value at the right boundary");
    // Compute both boundaries from the original lane before changing its outgoing shape.
    if (right_next!=points.begin() && (right_next==points.end() || controls[*right_next].tick!=right)) {
      if (right==cycle_end) invalid("CC boundary restore requires an in-cycle right boundary");
      const auto& prior=controls[*std::prev(right_next)];
      const auto* next=right_next==points.end() ? nullptr : &controls[*right_next];
      append(prior,right,boundary_value(prior,next,right),next ? prior.flags&0x10 : 0);
    }
    if (left_next!=points.begin()) {
      auto& prior=controls[*std::prev(left_next)];
      const auto* next=left_next==points.end() ? nullptr : &controls[*left_next];
      if (prior.flags&0xf0) {
        const auto value=boundary_value(prior,next,left-1);
        if (prior.tick==left-1) prior.flags&=0x0f;
        else append(prior,left-1,value,0);
      }
    }
  }
  for (auto& anchor:additions) controls.push_back(std::move(anchor));
  for (auto& point:interpolated) incoming.push_back(std::move(point));
}

std::string merge_midi_overlap(NativeTask& task,const MidiWriteSession& session,const MidiCycleMap& map,
                               PCM_source& source,std::string_view packed) {
  struct Note { MidiMergeEvent on,off; };
  constexpr int note_off_order=-2,controller_order=-1;
  const auto compare=[](const MidiMergeEvent& a,const MidiMergeEvent& b) {
    if (a.tick!=b.tick) return a.tick<b.tick;
    if (a.tick_order!=b.tick_order) return a.tick_order<b.tick_order;
    return a.order<b.order;
  };
  std::vector<MidiMergeEvent> untouched,controls;
  std::vector<Note> notes,incoming_notes;
  std::array<std::size_t,2048> open{};
  std::vector<MidiMergeEvent> events;
  const auto masked=[&](unsigned char status) { return (session.mode&(1<<(status&15)))!=0; };
  const auto collect=[&](MidiMergeEvent event,std::vector<Note>& paired) {
    if (event.note() && masked(event.status()) && !session.editable_cc_boundaries) {
      auto& at=open[event.key()];
      const bool on=(event.status()&0xf0)==0x90 && event.message[2]!=0;
      if (on) {
        if (at) invalid("Overlapping notes of the same channel and pitch require raw MIDI writing");
        paired.push_back({std::move(event),{}});
        at=paired.size();
      } else {
        if (!at || paired[at-1].on.tick>=event.tick) invalid("Expected distinct MIDI note pairs for overlap merging");
        paired[at-1].off=std::move(event);
        at=0;
      }
    } else if (event.control() && masked(event.status())) controls.push_back(std::move(event));
    else untouched.push_back(std::move(event));
  };
  std::int64_t tick=0;
  int order=0;
  while (!packed.empty()) {
    task.check();
    auto event=read_midi_merge_event(packed,tick,order++);
    if (event.bezier_data() && !events.empty() && events.back().control() && events.back().tick==tick &&
        (events.back().flags&0xf0)==0x50 && events.back().curve.empty()) {
      events.back().curve_flags=event.flags;
      events.back().curve=std::move(event.message);
    } else events.push_back(std::move(event));
  }
  for (auto& event:events) collect(std::move(event),notes);
  const auto notes_pending=[&] { return std::any_of(open.begin(),open.end(),[](auto at){ return at!=0; }); };
  if (notes_pending()) invalid("Expected a closed MIDI source note stream");
  if (session.editable_cc_boundaries) {
    const int first_generated=order;
    fit_midi_cc_boundaries(task,session,map,source,controls,order);
    if (session.subframe_cycles) {
      std::set<int> edited_ticks;
      for (const auto& point:controls) if (point.order>=first_generated) edited_ticks.insert(point.tick);
      for (auto& point:controls) if (edited_ticks.count(point.tick)) point.tick_order=controller_order;
      if (!session.retrigger_cycle_notes)
        for (auto& event:untouched) if (event.note() && ((event.status()&0xf0)==0x80 || event.message[2]==0) &&
                                        edited_ticks.count(event.tick)) event.tick_order=note_off_order;
    }
  }
  else if (session.cc_tolerance_value>=0) sample_midi_cc_boundaries(task,session,map,source,controls,order);
  std::vector<int> block_orders;
  if (session.interpolate_cc_pairs) {
    block_orders.reserve(session.blocks.size());
    for (const auto& block:session.blocks) {
      block_orders.push_back(order);
      order+=static_cast<int>(block.events.size());
    }
  }
  const auto map_event=[&](const MidiWriteSession::Block& block,const MIDI_event_t& input,double cycle,
                           int left,int right,std::size_t block_index,int event_index) {
    const auto position=map.ppq(block.time+static_cast<double>(input.frame_offset)/session.rate)-cycle;
    if (!(position>=-1 && position<=INT32_MAX) || !masked(input.midi_message[0]))
      invalid("Overlap merge events require a valid position and replacement channel");
    const auto override_tick=std::lower_bound(block.generated_note_ticks.begin(),block.generated_note_ticks.end(),event_index,
      [](const auto& entry,int index){return entry.first<index;});
    const auto at=override_tick!=block.generated_note_ticks.end() && override_tick->first==event_index ?
      override_tick->second : static_cast<int>(std::round(position));
    // A Note Off can quantize to the exclusive edge of the block.
    if (at<left || at>right || (session.subframe_cycles && at>=map.ticks) ||
        (at==right && (!input.is_note() || input.is_note_on())))
      invalid("A MIDI merge event did not resolve inside the source range");
    const auto input_order=session.interpolate_cc_pairs ? block_orders[block_index]+event_index : order++;
    MidiMergeEvent event{at,0,std::string(reinterpret_cast<const char*>(input.midi_message),3),input_order};
    event.tick_order=event.control() ? controller_order : (!input.is_note_on() ? note_off_order : 0);
    event.input_block=block_index;
    return event;
  };
  const auto apply_controllers=[&](std::vector<MidiMergeEvent>& points,const std::array<bool,2048>& written,
                                    int left,int right,bool interpolate) {
    if (std::none_of(written.begin(),written.end(),[](bool changed){return changed;})) return;
    std::stable_sort(controls.begin(),controls.end(),compare);
    if (session.restore_cc_boundaries) {
      restore_midi_cc_boundaries(controls,points,written,left,right,static_cast<int>(map.ticks),order,controller_order,interpolate);
    } else {
      std::array<int,2048> next_tick;
      next_tick.fill(-1);
      for (auto it=controls.rbegin();it!=controls.rend();++it) {
        const auto key=it->key();
        const auto next=next_tick[key];
        if (written[key] && (it->flags&0xf0) && it->tick<right &&
            (next>=right || (it->tick<left && (next<0 || next>=left))))
          invalid("A controller curve crosses the MIDI replacement range");
        next_tick[key]=it->tick;
      }
    }
    controls.erase(std::remove_if(controls.begin(),controls.end(),[&](const auto& event){
      return written[event.key()] && left<=event.tick && event.tick<right;
    }),controls.end());
  };
  events.clear();
  int note_range_start=0;
  double prior_end=0,prior_cycle=0;
  std::size_t run_end=0;
  std::array<bool,2048> paired_keys{};
  for (std::size_t index=0;!session.editable_cc_boundaries && index<session.blocks.size();++index) {
    task.check();
    const auto& block=session.blocks[index];
    const auto first=block.source_begin>=0 ? block.source_begin : map.ppq(block.time);
    const auto cycle=map.beginning(first);
    const auto end=block.time+static_cast<double>(block.frames)/session.rate;
    const auto [left,right]=midi_merge_range(block,map,session.rate,cycle);
    if (session.interpolate_cc_pairs && index==run_end) {
      run_end=index+1;
      while (run_end<session.blocks.size()) {
        const auto& previous=session.blocks[run_end-1];
        const auto& next=session.blocks[run_end];
        if (next.segment!=block.segment || std::abs(next.time-(previous.time+static_cast<double>(previous.frames)/session.rate))>1e-9) break;
        const auto next_cycle=map.beginning(map.ppq(next.time));
        if (next_cycle!=cycle && !session.interpolate_cc_cycles) break;
        if (next_cycle!=cycle && next_cycle!=cycle+map.ticks)
          invalid("Cross-cycle CC interpolation requires at most two adjacent source cycles");
        ++run_end;
      }
      paired_keys.fill(false);
      const auto mark_low_byte=[&](int key) {
        const int cc=key%128;
        if (cc>32 && cc<64 && cc!=38) paired_keys[key]=paired_keys[key-32]=true;
      };
      for (const auto& controller:controls) mark_low_byte(controller.key());
      for (auto at=index;at<run_end;++at) for (const auto& input:session.blocks[at].events)
        if ((input.midi_message[0]&0xf0)==0xb0) mark_low_byte((input.midi_message[0]&15)*128+input.midi_message[1]);
      std::array<bool,2048> written{};
      std::vector<MidiMergeEvent> points;
      for (auto at=index;at<run_end;++at) {
        const auto& part=session.blocks[at];
        const auto part_cycle=map.beginning(map.ppq(part.time));
        const auto [low,high]=midi_merge_range(part,map,session.rate,part_cycle);
        int event_index=0;
        for (const auto& input:part.events) {
          const auto current=event_index++;
          if ((input.midi_message[0]&0xf0)!=0xb0) continue;
          const auto key=(input.midi_message[0]&15)*128+input.midi_message[1];
          if (paired_keys[key]) {
            written[key]=true;
            auto point=map_event(part,input,part_cycle,low,high,at,current);
            const auto unwrapped=point.tick+part_cycle-cycle;
            if (unwrapped>INT32_MAX) invalid("Cross-cycle CC interpolation exceeds the source tick range");
            point.tick=static_cast<int>(unwrapped);
            points.push_back(std::move(point));
          }
        }
      }
      const auto& tail=session.blocks[run_end-1];
      const auto last_cycle=map.beginning(map.ppq(tail.time));
      const auto stop=midi_merge_range(tail,map,session.rate,last_cycle).second;
      if (last_cycle==cycle) apply_controllers(points,written,left,stop,true);
      else if (!points.empty()) {
        if (stop>=left || map.ticks>INT32_MAX/2)
          invalid("Cross-cycle CC interpolation requires disjoint source ranges and room to restore");
        const auto seam=static_cast<int>(map.ticks);
        std::array<bool,2048> before{},after{},known{};
        std::vector<MidiMergeEvent> doubled;
        for (const auto& point:points) (point.tick<seam ? before : after)[point.key()]=true;
        for (const auto& controller:controls) if (written[controller.key()]) {
          if (controller.tick>=seam) invalid("Cross-cycle CC interpolation requires original pairs inside the source cycle");
          if (controller.tick<=stop) known[controller.key()]=true;
          doubled.push_back(controller);
          auto copy=controller;
          copy.tick+=seam;
          doubled.push_back(std::move(copy));
        }
        for (std::size_t key=0;key<written.size();++key)
          if (written[key] && (!before[key] || !after[key] || !known[key]))
            invalid("Cross-cycle CC interpolation requires anchors on both sides and a known restore value in the next cycle");
        std::stable_sort(doubled.begin(),doubled.end(),compare);
        const auto first_generated=order;
        restore_midi_cc_boundaries(doubled,points,written,left,seam+stop,seam*2,order,controller_order,true);
        std::stable_sort(points.begin(),points.end(),compare);
        std::array<std::size_t,2048> at_seam{};
        for (std::size_t point_index=0;point_index<points.size() && points[point_index].tick<=seam;++point_index)
          at_seam[points[point_index].key()]=point_index+1;
        for (std::size_t key=0;key<written.size();++key) if (written[key]) {
          auto copy=points[at_seam[key]-1];
          if (copy.tick!=seam) {
            copy.tick=seam;
            copy.order=order++;
            points.push_back(std::move(copy));
          }
        }
        for (auto& point:points) if (point.tick>=seam) point.tick-=seam;
        for (auto& point:doubled) if (point.order>=first_generated) {
          point.tick-=seam;
          points.push_back(std::move(point));
        }
        controls.erase(std::remove_if(controls.begin(),controls.end(),[&](const auto& point) {
          return written[point.key()] && (point.tick>=left || point.tick<stop);
        }),controls.end());
      }
      for (auto& point:points) controls.push_back(std::move(point));
    }
    if (notes_pending()) {
      if (cycle!=prior_cycle || std::abs(block.time-prior_end)>1e-9)
        invalid("A MIDI note crosses a source cycle or a gap between write blocks");
    } else note_range_start=left;
    prior_end=end;
    prior_cycle=cycle;
    std::array<bool,2048> written_controls{};
    int event_index=0;
    for (const auto& input:block.events) {
      const auto current=event_index++;
      if ((input.midi_message[0]&0xf0)==0xb0 && paired_keys[(input.midi_message[0]&15)*128+input.midi_message[1]]) continue;
      auto event=map_event(block,input,cycle,left,right,index,current);
      if (event.control()) written_controls[event.key()]=true;
      events.push_back(std::move(event));
    }
    apply_controllers(events,written_controls,left,right,false);
    for (auto& event:events) collect(std::move(event),incoming_notes);
    events.clear();
    if (notes_pending()) continue;
    std::vector<Note> remaining;
    for (auto& note:notes) {
      if (note.off.tick<=note_range_start || note.on.tick>=right) remaining.push_back(std::move(note));
      else {
        if (note.on.tick<note_range_start) {
          auto head=note;
          head.off.tick=note_range_start;
          head.off.tick_order=note_off_order;
          remaining.push_back(std::move(head));
        }
        if (note.off.tick>right) {
          note.on.tick=right;
          note.on.order=order++;
          remaining.push_back(std::move(note));
        }
      }
    }
    for (auto& note:incoming_notes) remaining.push_back(std::move(note));
    incoming_notes.clear();
    notes.swap(remaining);
  }
  if (notes_pending()) invalid("Expected a closed MIDI overlap note stream");
  if (notes.size()*2+controls.size()+untouched.size()>MidiWriteSession::event_limit)
    throw Error("HANDLE_LIMIT","Merged MIDI source event limit reached");
  for (auto& note:notes) {
    untouched.push_back(std::move(note.on));
    untouched.push_back(std::move(note.off));
  }
  for (auto& control:controls) untouched.push_back(std::move(control));
  std::stable_sort(untouched.begin(),untouched.end(),compare);
  return pack_midi_merge_events(task,untouched);
}

std::string merge_midi_subframe_edit(NativeTask& task,const MidiWriteSession& staged,const MidiCycleMap& map,
                                   PCM_source& source,std::string_view snapshot) {
  bool merge_overlaps=false;
  auto notes=staged;
  notes.preparation.reset();
  notes.editable_cc_boundaries=false;
  notes.restore_cc_boundaries=false;
  notes.cc_tolerance_value=-1;
  for (auto& block:notes.blocks) {
    std::fill(block.active.begin()+64,block.active.begin()+128,0);
    block.events.erase(std::remove_if(block.events.begin(),block.events.end(),[](const auto& event){
      return !event.is_note();
    }),block.events.end());
    block.cc_ranges.clear();
  }
  notes.blocks.erase(std::remove_if(notes.blocks.begin(),notes.blocks.end(),[](const auto& block){
    return block.events.empty() && std::none_of(block.active.begin(),block.active.begin()+64,[](unsigned word){return word!=0;});
  }),notes.blocks.end());
  notes.blocks=split_midi_write_cycles(task,notes,map,merge_overlaps);
  const auto merged=notes.blocks.empty() ? std::string(snapshot) : merge_midi_overlap(task,notes,map,source,snapshot);
  return merge_midi_overlap(task,staged,map,source,merged);
}

Json stop_midi_write(NativeTask& task,MidiWriteSession& session,PCM_source* source) {
  if (session.blocks.empty()) {
    session.closed=true;
    return Json{{"blocks",0},{"closedNotes",0}};
  }
  if (session.hold_cycle_notes) {
    const auto map=midi_write_cycle_map(task,session.take,session.baseline.rate,source);
    transact_raw_midi(task,session.take,session.members,"Native MIDI cycle hold",
      [&](std::string_view snapshot) { return merge_midi_cycle_hold(task,session,map,snapshot); },&session.closed);
    return Json{{"blocks",session.blocks.size()},{"closedNotes",0}};
  }
  auto staged=session;
  const auto ended=staged.seal();
  const bool adjusted=session.baseline.rate!=1 || session.baseline.offset!=0;
#define MIDI_WRITE_SDK(name) reinterpret_cast<decltype(sdk_##name)>(task.host.native_function(#name))
  const auto create=MIDI_WRITE_SDK(MIDI_eventlist_Create);
  const auto destroy=MIDI_WRITE_SDK(MIDI_eventlist_Destroy);
  const auto get=MIDI_WRITE_SDK(MIDI_GetAllEvts);
  const auto restore=MIDI_WRITE_SDK(MIDI_SetAllEvts);
  const auto begin=MIDI_WRITE_SDK(Undo_BeginBlock2);
  const auto end=MIDI_WRITE_SDK(Undo_EndBlock2);
  const auto sort=MIDI_WRITE_SDK(MIDI_Sort);
  const auto item=MIDI_WRITE_SDK(GetMediaItemTake_Item);
  const auto update=MIDI_WRITE_SDK(UpdateItemInProject);
  const auto mark=MIDI_WRITE_SDK(MarkProjectDirty);
  const auto origin=MIDI_WRITE_SDK(MIDI_GetProjTimeFromPPQPos);
#undef MIDI_WRITE_SDK
  if (!create || !destroy || !get || !restore || !begin || !end || !sort || !item || !update || !mark)
    throw Error("NATIVE_UNAVAILABLE","Host MIDI edit and rollback functions are unavailable");
  if ((adjusted || session.single_cycle) && !origin) throw Error("NATIVE_UNAVAILABLE","Host MIDI time conversion is unavailable");
  const double first_tick=session.single_cycle ? midi_write_cycle_origin(session,
    midi_write_cycle_map(task,session.take,session.baseline.rate,source)) : 0;
  const double item_time=(adjusted || session.single_cycle) ? origin(session.take,first_tick) : session.baseline.position;
  if (!std::isfinite(item_time)) throw Error("NATIVE_RESULT","Host returned an invalid MIDI source origin");
  if (session.split_cycles) {
    const auto map=midi_write_cycle_map(task,session.take,session.baseline.rate,source);
    bool merge_overlaps=false;
    if (session.subframe_cycles && session.editable_cc_boundaries) {
      transact_raw_midi(task,session.take,session.members,"Native MIDI write",
        [&](std::string_view snapshot) { return merge_midi_subframe_edit(task,staged,map,*source,snapshot); },&session.closed);
      return Json{{"blocks",session.blocks.size()},{"closedNotes",ended}};
    }
    if (!session.editable_cc_boundaries) staged.blocks=split_midi_write_cycles(task,staged,map,merge_overlaps);
    if (merge_overlaps || session.restore_cc_boundaries || session.subframe_cycles) {
      transact_raw_midi(task,session.take,session.members,"Native MIDI write",
        [&](std::string_view snapshot) { return merge_midi_overlap(task,staged,map,*source,snapshot); },&session.closed);
      return Json{{"blocks",session.blocks.size()},{"closedNotes",ended}};
    }
  }
  if (adjusted || session.single_cycle || session.split_cycles) staged.blocks=align_midi_write_blocks(task,staged);
  std::vector<std::unique_ptr<MIDI_eventlist,decltype(destroy)>> lists;
  lists.reserve(staged.blocks.size());
  for (auto& block:staged.blocks) {
    task.check();
    std::unique_ptr<MIDI_eventlist,decltype(destroy)> list(create(),destroy);
    if (!list) throw Error("NATIVE_RESOURCE","Could not allocate a MIDI write block");
    for (auto& event:block.events) list->AddItem(&event);
    lists.push_back(std::move(list));
  }
  std::vector<char> before(native_bulk_buffer_capacity);
  int bytes=static_cast<int>(before.size());
  auto* media_item=item(session.take);
  if (!media_item || !get(session.take,before.data(),&bytes) || bytes<0 || bytes>static_cast<int>(before.size()))
    throw Error("NATIVE_RESULT","Could not snapshot the MIDI take before writing");
  std::vector<char> verify(session.split_cycles ? native_bulk_buffer_capacity : 0);
  const auto matches_before=[&](MediaItem_Take* take) {
    int size=static_cast<int>(verify.size());
    return get(take,verify.data(),&size) && size==bytes && (!size || std::memcmp(verify.data(),before.data(),size)==0);
  };
  if (session.split_cycles && std::any_of(session.members.begin(),session.members.end(),
      [&](const auto& member){ return !matches_before(member.first); }))
    throw Error("NATIVE_RESULT","Pool members did not expose an identical source before the split-cycle write");
  auto* project=static_cast<ReaProject*>(task.project);
  task.check();
  task.interact([&] {
    session.closed=true;
    begin(project);
    bool accepted=true;
    for (std::size_t i=0;i<staged.blocks.size();++i) {
      auto& block=staged.blocks[i];
      midi_realtime_write_struct_t write{};
      write.global_time=block.time;
      write.global_item_time=session.split_cycles ? block.cycle_time : item_time;
      write.srate=session.rate;
      write.length=block.frames;
      write.overwritemode=session.mode;
      write.events=lists[i].get();
      write.item_playrate=session.baseline.rate;
      write.overwrite_actives=block.active.data();
      if (source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr)<=0) {
        accepted=false;
        break;
      }
    }
    bool recovered=accepted || restore(session.take,before.data(),bytes);
    if (session.members.empty()) {
      sort(session.take);
      update(media_item);
    } else for (const auto& [take,member_item]:session.members) {
      sort(take);
      update(member_item);
    }
    if (!accepted && session.split_cycles && recovered)
      recovered=matches_before(session.take) && std::all_of(session.members.begin(),session.members.end(),
        [&](const auto& member){ return matches_before(member.first); });
    if (accepted || !recovered || !session.split_cycles) mark(project);
    end(project,"Native MIDI write",accepted || !recovered || !session.split_cycles ? -1 : 0);
    if (!accepted) throw Error("NATIVE_RESULT",recovered ? "REAPER rejected a MIDI block and the take was restored" :
      "REAPER rejected a MIDI block and could not restore the take");
  });
  return Json{{"blocks",session.blocks.size()},{"closedNotes",ended}};
}

int midi_preparation_revision(NativeTask& task) {
  const auto revision=reinterpret_cast<decltype(sdk_GetProjectStateChangeCount)>(
    task.host.native_function("GetProjectStateChangeCount"));
  if (!revision) throw Error("NATIVE_UNAVAILABLE","Host MIDI preparation revision is unavailable");
  return revision(static_cast<ReaProject*>(task.project));
}

MidiPreparationTempo midi_preparation_tempo(NativeTask& task) {
  const auto count=reinterpret_cast<decltype(sdk_CountTempoTimeSigMarkers)>(task.host.native_function("CountTempoTimeSigMarkers"));
  const auto get=reinterpret_cast<decltype(sdk_GetTempoTimeSigMarker)>(task.host.native_function("GetTempoTimeSigMarker"));
  const auto initial=reinterpret_cast<decltype(sdk_TimeMap_GetTimeSigAtTime)>(task.host.native_function("TimeMap_GetTimeSigAtTime"));
  if (!count || !get || !initial) throw Error("NATIVE_UNAVAILABLE","Host MIDI preparation tempo map is unavailable");
  auto* project=static_cast<ReaProject*>(task.project);
  MidiPreparationTempo map;
  auto& [initial_num,initial_denom,initial_bpm]=map.initial;
  initial(project,0,&initial_num,&initial_denom,&initial_bpm);
  if (!std::isfinite(initial_bpm)) throw Error("NATIVE_RESULT","Invalid initial tempo");
  for (int i=0,n=count(project);i<n;++i) {
    task.check();
    auto& [time,measure,beat,bpm,num,denom,ramp]=map.markers.emplace_back();
    if (!get(project,i,&time,&measure,&beat,&bpm,&num,&denom,&ramp) ||
        !std::isfinite(time) || !std::isfinite(beat) || !std::isfinite(bpm))
      throw Error("NATIVE_RESULT","Invalid tempo marker during MIDI preparation");
  }
  return map;
}

Json prepare_midi_curve_write(NativeTask& task,MidiWriteSession& session,PCM_source* source) {
  if (!session.split_cycles || !session.editable_cc_boundaries || session.blocks.empty())
    invalid("MIDI preparation requires a staged, editable split-cycle CC write");
  const int revision=midi_preparation_revision(task);
  auto tempo=midi_preparation_tempo(task);
  if (!session.preparation) {
    const auto get=reinterpret_cast<decltype(sdk_MIDI_GetAllEvts)>(task.host.native_function("MIDI_GetAllEvts"));
    if (!get) throw Error("NATIVE_UNAVAILABLE","Host raw MIDI snapshot is unavailable");
    auto preparation=std::make_shared<MidiCurvePreparation>();
    preparation->before.resize(native_bulk_buffer_capacity);
    int bytes=static_cast<int>(preparation->before.size());
    if (!get(session.take,preparation->before.data(),&bytes) || bytes<0 || bytes>native_bulk_buffer_capacity)
      throw Error("NATIVE_RESULT","Could not snapshot the editable MIDI source");
    preparation->before.resize(bytes);
    preparation->revision=revision;
    preparation->tempo=std::move(tempo);
    session.preparation=std::move(preparation);
  } else if (session.preparation->revision!=revision || !session.preparation->tempo.matches(tempo))
    throw Error("INVALID_HANDLE","Project changed during MIDI preparation");
  auto& preparation=*session.preparation;
  if (preparation.ready) return Json{{"status","ready"}};
  preparation.cursor=0;
  preparation.work=0;
  try {
#ifdef REAWEB_CC_PREPARE_PROFILE
    auto staged=[&] {
      MidiCurvePreparation::Timing elapsed{preparation.session_clone_us};
      return session;
    }();
#else
    auto staged=session;
#endif
    preparation.closed_notes=staged.seal();
    const auto map=midi_write_cycle_map(task,session.take,session.baseline.rate,source);
    preparation.packed=staged.subframe_cycles
      ? merge_midi_subframe_edit(task,staged,map,*source,preparation.before)
      : merge_midi_overlap(task,staged,map,*source,preparation.before);
    if (preparation.cursor!=preparation.windows.size())
      throw Error("INVALID_HANDLE","MIDI preparation did not reproduce its decoder sequence");
    preparation.windows.clear();
    preparation.states.clear();
    preparation.completed_lanes.clear();
    preparation.ready=true;
    return Json{{"status","ready"}};
  } catch (const MidiCurvePreparation::Pause&) {
    return Json{{"status","pending"}};
  }
}

Json begin_midi_write(NativeTask& task,const Json& args,MediaItem_Take* take,PCM_source* source) {
  require_midi_write_stopped(task);
  if (args.size()!=3 || !args[2].is_object()) invalid("Expected MIDI write session options");
  const auto& options=args[2];
  if (!options.contains("sampleRate") ||
      options.size()!=1+options.contains("time")+options.contains("mode")+options.contains("pooled")+
        options.contains("singleCycle")+options.contains("splitCycles")+options.contains("cycleNotes")+options.contains("overlap")+
        options.contains("ccBoundary")+options.contains("ccInterpolation")+options.contains("ccTolerance")+options.contains("subframeCycles") ||
      (options.contains("pooled") && !options.at("pooled").is_boolean()) ||
      (options.contains("singleCycle") && !options.at("singleCycle").is_boolean()) ||
      (options.contains("splitCycles") && !options.at("splitCycles").is_boolean()) ||
      (options.contains("subframeCycles") && !options.at("subframeCycles").is_boolean()))
    invalid("Invalid MIDI write session options");
  const int rate=integer(options.at("sampleRate"),1,768000);
  const int mode=integer(options.value("mode",Json(1)),1,0x1ffff);
  if (mode!=1 && mode<=0x10000) invalid("Expected full replacement or a channel mask");
  const auto baseline=midi_write_baseline(task,take);
  const auto path=source->GetFileName();
  if ((path && *path) || !std::isfinite(baseline.rate) || baseline.rate<=0 || !std::isfinite(baseline.offset))
    throw Error("NATIVE_UNAVAILABLE","MIDI write sessions require in-project MIDI with valid source timing");
  const bool single_cycle=options.value("singleCycle",false);
  const bool split_cycles=options.value("splitCycles",false);
  const auto cycle_notes=options.contains("cycleNotes") ? string_arg(options.at("cycleNotes")) : std::string{};
  const bool retrigger=cycle_notes=="retrigger",hold=cycle_notes=="hold";
  const bool last_wins=options.contains("overlap");
  const bool restore_cc=options.contains("ccBoundary");
  const bool subframe_cycles=options.value("subframeCycles",false);
  if ((options.contains("cycleNotes") && !retrigger && !hold) ||
      (last_wins && string_arg(options.at("overlap"))!="lastWins") ||
      ((retrigger || hold || last_wins) && !split_cycles) || (hold && last_wins) ||
      (retrigger && last_wins && !subframe_cycles))
    invalid("Combining retrigger and lastWins requires subframeCycles");
  if (hold && options.contains("mode")) invalid("Cycle hold appends to unused pitches and does not accept a replacement mode");
  if (last_wins && mode==1) invalid("Overlapping cycle writes require channel-masked replacement");
  if (subframe_cycles && (!split_cycles || (!last_wins && !retrigger) || mode==1))
    invalid("Subframe note writing requires channel-masked lastWins or retrigger replacement");
  if (restore_cc && ((!last_wins && !(subframe_cycles && retrigger)) ||
                     string_arg(options.at("ccBoundary"))!="restore"))
    invalid("CC boundary restore requires overlap lastWins or subframe retrigger");
  const bool interpolate_cc=options.contains("ccInterpolation");
  const auto interpolation=interpolate_cc ? string_arg(options.at("ccInterpolation")) : std::string{};
  const bool interpolate_cycles=interpolation=="linear14Cycle";
  if (interpolate_cc && (!restore_cc || (interpolation!="linear14" && !interpolate_cycles)))
    invalid("CC interpolation requires ccBoundary restore and linear14 or linear14Cycle interpolation");
  const auto tolerance=options.value("ccTolerance",Json());
  int tolerance_value=-1;
  double tolerance_ticks=0;
  bool editable_cc=false;
  bool editable_cross_cycle=false;
  bool editable_seam=false;
  bool editable_seam_reset=false;
  bool editable_seam_tail=false;
  int fit_anchors=48;
  int verification_seconds=128;
  if (options.contains("ccTolerance")) {
    if (!restore_cc || !tolerance.is_object() ||
        tolerance.size()!=2+tolerance.contains("editable")+tolerance.contains("crossCycle")+
          tolerance.contains("maxAnchors")+tolerance.contains("seam")+tolerance.contains("verificationSeconds") ||
        !tolerance.contains("value") || !tolerance.contains("ticks") ||
        (tolerance.contains("editable") && !tolerance.at("editable").is_boolean()))
      invalid("CC tolerance requires ccBoundary restore, a value error and a source tick error");
    editable_cc=tolerance.value("editable",false);
    if (tolerance.contains("crossCycle")) {
      if (!editable_cc || string_arg(tolerance.at("crossCycle"))!="lastWins")
        invalid("Cross-cycle CC precedence requires editable fitting and crossCycle lastWins");
      editable_cross_cycle=true;
    }
    if (tolerance.contains("seam")) {
      const auto& seam=string_arg(tolerance.at("seam"));
      if (!editable_cc || (seam!="anchored" && seam!="reset" && seam!="tail" && seam!="both"))
        invalid("CC seam replacement requires editable fitting and seam anchored, reset, tail, or both");
      editable_seam=seam=="anchored";
      editable_seam_reset=seam=="reset" || seam=="both";
      editable_seam_tail=seam=="tail" || seam=="both";
      if ((editable_seam_reset || editable_seam_tail) && !split_cycles) invalid("Explicit CC seam writes require splitCycles");
    }
    if (tolerance.contains("maxAnchors")) {
      if (!editable_cc) invalid("A CC anchor budget requires editable fitting");
      fit_anchors=integer(tolerance.at("maxAnchors"),48,96);
    }
    if (tolerance.contains("verificationSeconds")) {
      if (!editable_cc) invalid("A CC verification budget requires editable fitting");
      verification_seconds=integer(tolerance.at("verificationSeconds"),1,256);
    }
    tolerance_value=integer(tolerance.at("value"),0,editable_cc ? 16383 : 127);
    tolerance_ticks=finite(tolerance.at("ticks"));
    if (tolerance_ticks<0 || tolerance_ticks>1) invalid("CC tolerance must be between zero and one source tick");
    if (editable_cc && interpolate_cc) invalid("Editable CC fitting cannot be combined with ccInterpolation");
  }
  if (single_cycle && split_cycles) invalid("Choose one MIDI source cycle mode");
  if (subframe_cycles && restore_cc && !editable_cc) invalid("Subframe controller writing requires editable CC fitting");
  if (baseline.loop && (baseline.rate!=1 || baseline.offset!=0) && !single_cycle && !split_cycles)
    throw Error("NATIVE_UNAVAILABLE","Adjusted MIDI take timing requires an explicit source cycle mode when looping is enabled");
  if ((single_cycle || split_cycles) && !baseline.loop) invalid("MIDI source cycle modes require source looping");
  const double time=finite(options.value("time",Json(baseline.position)));
  if (task.handles.registrations.size()>=128) throw Error("HANDLE_LIMIT","Document registration limit reached");
  auto state=std::make_shared<MidiWriteSession>(MidiWriteSession{args[0],task.project,take,rate,mode,time,time,baseline});
  state->pooled=options.value("pooled",false);
  state->single_cycle=single_cycle;
  state->split_cycles=split_cycles;
  state->subframe_cycles=subframe_cycles;
  state->retrigger_cycle_notes=retrigger;
  state->hold_cycle_notes=hold;
  state->last_cycle_write_wins=last_wins;
  state->restore_cc_boundaries=restore_cc;
  state->interpolate_cc_pairs=interpolate_cc;
  state->interpolate_cc_cycles=interpolate_cycles;
  state->editable_cc_boundaries=editable_cc;
  state->editable_cc_cross_cycle=editable_cross_cycle;
  state->editable_cc_seam=editable_seam;
  state->editable_cc_seam_reset=editable_seam_reset;
  state->editable_cc_seam_tail=editable_seam_tail;
  state->cc_fit_anchors=fit_anchors;
  state->cc_verification_seconds=verification_seconds;
  state->cc_tolerance_value=tolerance_value;
  state->cc_tolerance_ticks=tolerance_ticks;
  state->members=midi_pool_members(task,source,take,state->pooled,&state->pool_id);
  if (!state->contains(time)) invalid("MIDI write start is outside the take");
  auto registration=std::make_shared<NativeRegistration>();
  registration->type="MIDI write session";
  registration->read=[state] {
    if (state->closed) return Json{{"status","closed"}};
    const auto& preparation=state->preparation;
    if (!preparation) return Json{{"status","staged"}};
    Json value={{"status",preparation->ready ? "ready" : "pending"},
      {"decoderWindows",preparation->ready ? preparation->cursor : preparation->windows.size()},
      {"decoderStateBytes",preparation->state_bytes},{"tracePoints",preparation->events},
      {"controllerCacheBytes",preparation->lane_cache_bytes},{"reusedControllerFits",preparation->reused_lanes},
      {"reusedDecoderWindows",preparation->reused_windows},{"decoderStateLoads",preparation->decoder_loads},
      {"referenceDecoderReads",preparation->reference_reads},{"sharedReferenceWindows",preparation->shared_reference_windows},
      {"sharedReferencePrefixes",preparation->shared_reference_prefixes}};
#ifdef REAWEB_CC_PREPARE_PROFILE
    value["profile"]={{"sessionCloneUs",preparation->session_clone_us},
      {"decoderStateUs",preparation->decoder_state_us},{"decodeUs",preparation->decode_us},
      {"laneFitInclusiveUs",preparation->lane_fit_us},{"laneCacheUs",preparation->lane_cache_us},
      {"decoderCreateUs",preparation->decoder_create_us},{"decoderLoadUs",preparation->decoder_load_us},
      {"decoderGetSamplesUs",preparation->decoder_samples_us},
      {"decoderStateCopies",preparation->decoder_state_copies},{"laneEventCopies",preparation->lane_event_copies}};
#endif
    return value;
  };
  registration->midi_write=[state](NativeTask& task,const std::string& method,const Json& args)->Json {
    if (args[0].size()!=1) invalid("Expected one MIDI write session handle");
    if (!(task.access&2)) throw Error("PERMISSION_DENIED","Editing MIDI requires write access");
    if (state->closed || state->project!=task.project) throw Error("INVALID_HANDLE","MIDI write session is closed");
    require_midi_write_stopped(task);
    auto* source=static_cast<PCM_source*>(task.resolve(state->source,"PCM_source*"));
    if (!midi_write_baseline(task,state->take).matches(state->baseline))
      throw Error("INVALID_HANDLE","MIDI take events or timing changed");
    if (state->preparation && (method=="Write" || method=="Seek"))
      throw Error("RESOURCE_BUSY","Reset or finish the current MIDI preparation before changing its blocks");
    if (method=="Write" && args.size()==4) return state->write(task,args[2],integer(args[3],2,native_bulk_buffer_capacity));
    if (method=="Seek" && args.size()==3) {
      if (state->hold_cycle_notes) invalid("Cycle hold requires contiguous writes without Seek");
      const auto time=finite(args[2]);
      if (!state->contains(time)) invalid("MIDI write seek is outside the take");
      const auto closed=state->seal();
      state->time=time;
      ++state->segment;
      return Json{{"closedNotes",closed}};
    }
    if (method=="Reset" && args.size()==2) {
      state->preparation.reset();
      state->blocks.clear();
      state->input_blocks=0;
      state->events=0;
      state->active.fill(0);
      state->segment=0;
      state->time=state->start;
      return nullptr;
    }
    if ((method=="Stop" || method=="Prepare") && args.size()==2) {
      std::string pool;
      const auto members=midi_pool_members(task,source,state->take,state->pooled,&pool);
      if (pool!=state->pool_id || members!=state->members)
        throw Error("INVALID_HANDLE","MIDI pool membership changed");
      if (method=="Prepare") return prepare_midi_curve_write(task,*state,source);
      if (const auto preparation=state->preparation) {
        if (preparation->revision!=midi_preparation_revision(task) || !preparation->tempo.matches(midi_preparation_tempo(task)))
          throw Error("INVALID_HANDLE","Project changed during MIDI preparation");
        if (!preparation->ready) throw Error("RESOURCE_BUSY","MIDI preparation has not finished");
        transact_raw_midi(task,state->take,state->members,"Native MIDI write",[&](std::string_view snapshot) {
          if (snapshot!=preparation->before) throw Error("INVALID_HANDLE","MIDI source changed during preparation");
          return preparation->packed;
        },&state->closed);
        state->preparation.reset();
        return Json{{"blocks",state->blocks.size()},{"closedNotes",preparation->closed_notes}};
      }
      return stop_midi_write(task,*state,source);
    }
    invalid("Invalid MIDI write session method or arguments");
  };
  const auto key=external_token();
  task.handles.registrations.emplace(key,std::move(registration));
  return Json{{"handle",key}};
}

Json resource_method(NativeTask& task,const Json& args) {
  if (!args.is_array() || args.size()<2 || !args[0].is_object() || !args[0].contains("handle"))
    invalid("Expected an owned SDK interface, method name and arguments");
  const auto& token=string_arg(args[0].at("handle"));
  const auto& method=string_arg(args[1]);
  if (method=="ActivateMidiEditor") return activate_midi_editor(task,args);
  if (method=="AttachMidiFile" || method=="AttachMidiEvents") return attach_managed_midi(task,args,method=="AttachMidiEvents");
  if (method=="ManageMidiNoteRelease") return manage_midi_note_release(task,args);
  if (method=="ReconnectGroup") return reconnect_midi_group(task,args);
  const auto registration=task.handles.registrations.find(token);
  if (registration!=task.handles.registrations.end() && registration->second->step_peak_scan) {
    if (method!="Step" || args.size()!=2 || args[0].size()!=1)
      invalid("Expected a peak scan handle and Step");
    return registration->second->step_peak_scan(task);
  }
  if (registration!=task.handles.registrations.end() && registration->second->midi_write)
    return registration->second->midi_write(task,method,args);
  if (registration!=task.handles.registrations.end() && registration->second->retry_media_move && method=="Retry") {
    if (args.size()!=2 || args[0].size()!=1) invalid("Expected a retained media move handle");
    return registration->second->retry_media_move(task);
  }
  if (registration!=task.handles.registrations.end() && registration->second->update_midi_release &&
      (method=="Update" || method=="PrepareStop" || method=="ConfirmStop" || method=="FinishStop" || method=="Reconnect")) {
    if (args.size()!=3 || args[0].size()!=1) invalid("Expected a MIDI release handle and update fields");
    return registration->second->update_midi_release(task,method,args[2]);
  }
  if (registration!=task.handles.registrations.end() && registration->second->update_preview && method=="Update") {
    if (args.size()!=3 || args[0].size()!=1) invalid("Expected a preview handle and update fields");
    if (!(task.access&2)) throw Error("PERMISSION_DENIED","Preview updates require write access");
    return registration->second->update_preview(args[2]);
  }
  if (registration!=task.handles.registrations.end() && method=="SetSliceTempo") {
    if (args.size()!=3 || args[0].size()!=1) invalid("Expected a REX preview handle and BPM or tempo schedule");
    if (!(task.access&2)) throw Error("PERMISSION_DENIED","Preview tempo changes require write access");
    if (!registration->second->retime_preview)
      throw Error("NATIVE_UNAVAILABLE","Tempo changes require a fixed BPM REX track preview started without scheduling flags");
    return task.interact([&]{return registration->second->retime_preview(args[2]);});
  }
  if (registration!=task.handles.registrations.end() && method=="AppendSliceTempo" && registration->second->append_preview_tempo) {
    if (args.size()!=3 || args[0].size()!=1) invalid("Expected a REX preview handle and tempo queue batch");
    if (!(task.access&2)) throw Error("PERMISSION_DENIED","Preview tempo changes require write access");
    return task.interact([&]{return registration->second->append_preview_tempo(args[2]);});
  }
  if (registration!=task.handles.registrations.end() && method=="SeekProject" && registration->second->seek_preview_project) {
    if (args.size()!=3 || args[0].size()!=1) invalid("Expected a REX preview handle and project time");
    if (!(task.access&2)) throw Error("PERMISSION_DENIED","Preview project seek requires write access");
    return task.interact([&]{return registration->second->seek_preview_project(args[2]);});
  }
  if (registration!=task.handles.registrations.end() && registration->second->type=="buffer") {
    if (method=="Size" && args.size()==2) return byte_buffer(task,args[0])->size();
    if (args.size()!=4) invalid("Expected a buffer offset and length or byte array");
    const auto buffer=byte_buffer(task,args[0]);
    const size_t offset=integer(args[2],0,static_cast<int>(buffer->size()));
    if (method=="WriteDoubles") {
      const auto& values=args[3];
      if (!values.is_array() || values.size()>8192 || offset%sizeof(double) ||
          values.size()>(buffer->size()-offset)/sizeof(double))
        invalid("Sample range is misaligned or exceeds the buffer extent");
      std::vector<double> samples;
      samples.reserve(values.size());
      for (const auto& value:values) samples.push_back(finite(value));
      if (!samples.empty()) std::memcpy(buffer->data()+offset,samples.data(),samples.size()*sizeof(double));
      return nullptr;
    }
    if (method=="WriteBytes") {
      const auto& data=args[3];
      if (!data.is_array() || data.size()>16384 || data.size()>buffer->size()-offset)
        invalid("Byte range exceeds the buffer or per-call extent");
      Slot slot;
      bytes(data,data.size(),slot);
      std::copy_n(slot.buffer.begin(),data.size(),buffer->begin()+offset);
      return nullptr;
    }
    if (method=="ReadBytes") {
      const size_t count=integer(args[3],0,16384);
      if (count>buffer->size()-offset) invalid("Byte range exceeds the buffer extent");
      return std::vector<unsigned char>(buffer->begin()+offset,buffer->begin()+offset+count);
    }
    if (method=="ReadDoubles") {
      const size_t count=integer(args[3],0,8192);
      if (offset%sizeof(double) || count>(buffer->size()-offset)/sizeof(double))
        invalid("Sample range is misaligned or exceeds the buffer extent");
      Json values=Json::array();
      for (size_t i=0;i<count;++i) {
        double value;
        std::memcpy(&value,buffer->data()+offset+i*sizeof(double),sizeof(double));
        values.push_back(encode(value));
      }
      return values;
    }
    invalid("Unknown document buffer method");
  }
  if (registration!=task.handles.registrations.end() &&
      (registration->second->type=="bitmap pixels" || registration->second->type=="bitmap storage")) {
    const bool write=method=="WriteSpan";
    if ((!write && method!="ReadSpan") || args.size()!=4) invalid("Expected a pixel offset and count or pixel array");
    if (write && !(task.access&2)) throw Error("PERMISSION_DENIED","Bitmap writes require write access");
    const auto bitmap=static_cast<LICE_IBitmap*>(registration->second->bitmap_storage());
    const auto view=bitmap_pixels(task,bitmap,bitmap->getBits());
    const int total=view.stride*view.height;
    const int offset=integer(args[2],0,total-1);
    if (write && !args[3].is_array()) invalid("Expected a pixel array");
    const int max_count=std::min(8192,registration->second->type=="bitmap storage"
      ? total-offset : view.width-offset%view.stride);
    const int count=write ? integer(Json(args[3].size()),0,max_count) : integer(args[3],0,max_count);
    auto pixels=view.bits+offset;
    if (!write) return std::vector<LICE_pixel>(pixels,pixels+count);
    std::vector<LICE_pixel> values;
    values.reserve(count);
    for (const auto& value:args[3]) values.push_back(uint32(value));
    std::copy(values.begin(),values.end(),pixels);
    return nullptr;
  }
  const auto source_entry=task.handles.objects.find(token);
  if (source_entry!=task.handles.objects.end() && source_entry->second.type=="PCM_source*" &&
      (method=="Extended" || method=="AuditionStatus" || method=="GetPeakInfo" || method=="GetSamples" || method=="BeginMidiWrite" ||
       method=="ConvertMidiToInProject" || method=="WriteRawMidi" || method=="WriteMidiState")) {
    const auto source=static_cast<PCM_source*>(task.resolve(args[0],"PCM_source*"));
    const auto source_resource=task.handles.resources.find(token);
    const auto contract=source_resource==task.handles.resources.end() ? nullptr : std::get_deleter<OwnedResource>(source_resource->second);
    if (method=="AuditionStatus") {
      if (args.size()!=2) invalid("Expected an audition source handle");
      if (!contract || contract->source_midi_preview!=REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1)
        throw Error("NATIVE_UNAVAILABLE","The PCM source did not declare audition completion");
      task.check();
      contract->poll_preview_completion(*source);
      return {{"active",bool(contract->preview_events)},{"generation",std::to_string(contract->preview_generation)}};
    }
    if (method=="GetSamples") {
      if (!contract || !contract->source_slice_decoder)
        throw Error("NATIVE_UNAVAILABLE","GetSamples requires a transferred slice decoder");
      if (args.size()!=6) invalid("Expected sample rate, channel count, start time and frame count");
      PCM_source_transfer_t block{};
      block.samplerate=integer(args[2],1,768000);
      const int channels=integer(args[3],1,64);
      block.nch=channels;
      block.time_s=finite(args[4]);
      const int capacity=integer(args[5],1,8192/channels);
      block.length=capacity;
      if (block.time_s<0) invalid("Expected a nonnegative slice position");
      std::vector<ReaSample> samples(static_cast<std::size_t>(capacity)*channels);
      block.samples=samples.data();
      source->GetSamples(&block);
      if (block.nch!=channels || block.length!=capacity || block.samples_out<0 || block.samples_out>capacity)
        throw Error("NATIVE_RESULT","The slice returned an invalid sample extent");
      samples.resize(static_cast<std::size_t>(block.samples_out)*channels);
      task.check();
      return Json{{"frames",block.samples_out},{"channels",channels},{"samples",samples}};
    }
    if (method=="GetPeakInfo") {
      if (args.size()!=3) invalid("Expected a peak block");
      Slot slot;
      peak_block(task,args[2],slot);
      source->GetPeakInfo(&slot.peaks);
      task.check();
      return peak_result(slot);
    }
    const bool named=method=="BeginMidiWrite" || method=="ConvertMidiToInProject" || method=="WriteRawMidi" || method=="WriteMidiState";
    if (!named && args.size()<3) invalid("Expected a PCM source operation");
    const auto operation=named ? 0 : integer(args[2],0,INT32_MAX);
    const auto opaque=[](int value){return reinterpret_cast<void*>(static_cast<intptr_t>(value));};
    auto* project=static_cast<ReaProject*>(task.project);
    const auto sort_midi=reinterpret_cast<decltype(sdk_MIDI_Sort)>(task.host.native_function("MIDI_Sort"));
    const auto update_item=reinterpret_cast<decltype(sdk_UpdateItemInProject)>(task.host.native_function("UpdateItemInProject"));
    const auto mark_dirty=reinterpret_cast<decltype(sdk_MarkProjectDirty)>(task.host.native_function("MarkProjectDirty"));
    std::vector<std::pair<MediaItem_Take*,MediaItem*>> shared_takes;
    const auto project_midi=[&](bool write,bool pooled=false) {
      const char* type=source->GetType();
      const bool is_pool=type && !std::strcmp(type,"MIDIPOOL");
      if (!type || (std::strcmp(type,"MIDI") && !(write && is_pool)))
        throw Error("NATIVE_UNAVAILABLE","This operation requires a MIDI take source");
      const auto parent=task.handles.objects.find(source_entry->second.parent);
      if (parent==task.handles.objects.end() || parent->second.type!="MediaItem_Take*")
        throw Error("NATIVE_UNAVAILABLE","This operation requires a project-owned MIDI take");
      auto* take=static_cast<MediaItem_Take*>(task.resolve(Json{{"handle",source_entry->second.parent}},"MediaItem_Take*"));
      if (write) {
        if (!(task.access&2)) throw Error("PERMISSION_DENIED","Editing a MIDI source requires write access");
        if (!named) {
          shared_takes=midi_pool_members(task,source,take,pooled);
          if (!shared_takes.empty() && (!sort_midi || !update_item || !mark_dirty))
            throw Error("NATIVE_UNAVAILABLE","The host cannot refresh all shared MIDI takes");
        }
      }
      return take;
    };
    const auto refresh_pool=[&] {
      for (const auto& [take,item]:shared_takes) {
        sort_midi(take);
        update_item(item);
      }
      if (!shared_takes.empty()) mark_dirty(project);
    };
    if (method=="BeginMidiWrite") return begin_midi_write(task,args,project_midi(true),source);
    if (method=="WriteRawMidi") return write_raw_midi(task,args,project_midi(true),source);
    if (method=="WriteMidiState") return write_midi_state(task,args,project_midi(true),source);
    if (method=="ConvertMidiToInProject") {
      if (args.size()!=2) invalid("Expected a MIDI source handle");
      return convert_midi_to_in_project(task,project_midi(true),source);
    }
    if (operation==PCM_SOURCE_EXT_OPENEDITOR || (operation==PCM_SOURCE_EXT_SETASSECONDARYSOURCE && contract)) {
      if ((task.access&18)!=18)
        throw Error("PERMISSION_DENIED","Opening a MIDI editor requires write and host UI access");
      const auto type=source->GetType();
      if (!contract || !contract->transferable || contract->transferred || contract->snapshot ||
          source_resource->second.get()!=source || !type || std::strcmp(type,"MIDI") || source->GetSource())
        throw Error("NATIVE_UNAVAILABLE","Expected an independently owned MIDI source");
      const auto status=[](PCM_source* s) {
        return s->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
      };
      if (status(source)!=0) throw Error("RESOURCE_BUSY","The MIDI source already has an editor");
      void* destination=nullptr;
      if (operation==PCM_SOURCE_EXT_OPENEDITOR) {
        if (args.size()<4 || args.size()>6 || (args.size()>4 && !args[4].is_null()) ||
            (args.size()>5 && !args[5].is_null())) invalid("Expected the main window and optional null arguments");
        const auto main_window=reinterpret_cast<decltype(sdk_GetMainHwnd)>(task.host.native_function("GetMainHwnd"));
        destination=task.resolve(args[3],"HWND");
        if (!main_window || !destination || destination!=main_window()) invalid("Expected REAPER's main window");
      } else {
        if (args.size()!=4) invalid("Expected a primary MIDI take source or null");
        if (!args[3].is_null()) {
          auto* primary=static_cast<PCM_source*>(task.resolve(args[3],"PCM_source*"));
          const auto& entry=task.handles.objects.at(string_arg(args[3].at("handle")));
          const auto parent=task.handles.objects.find(entry.parent);
          if (!primary->GetType() || std::strcmp(primary->GetType(),"MIDI") ||
              parent==task.handles.objects.end() || parent->second.type!="MediaItem_Take*" || status(primary)!=1)
            throw Error("NATIVE_UNAVAILABLE","Expected an open primary MIDI take source");
          destination=primary;
        }
      }
      // Keep the source alive across document teardown until the editor confirms detachment.
      auto guard=std::make_shared<NativeMidiAttachment>();
      guard->project=nullptr;
      guard->attached=[owner=source_resource->second,status] {return status(static_cast<PCM_source*>(owner.get()))!=0;};
      guard->release=[source,live=guard->attached] {
        if (live()) source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,reinterpret_cast<void*>(1),nullptr,nullptr);
        return !live();
      };
      guard->release_for_save=[] {return true;};
      auto& pins=task.handles.midi_attachments;
      pins[token]=guard;
      const int response=task.interact([&]{return source->Extended(operation,destination,nullptr,nullptr);});
      if (!guard->attached()) pins.erase(token);
      return Json{{"returnValue",response}};
    }
    Json out;
    int result;
    switch (operation) {
    case PCM_SOURCE_EXT_SETASSECONDARYSOURCE:
    case PCM_SOURCE_EXT_SETSECONDARYSOURCELIST: {
      const bool list=operation==PCM_SOURCE_EXT_SETSECONDARYSOURCELIST;
      if (args.size()<4 || args.size()>5)
        invalid("Expected a primary MIDI take source or a secondary source list");
      if ((task.access&18)!=18)
        throw Error("PERMISSION_DENIED","Changing secondary sources requires write and host UI access");
      const auto take_of=[&](PCM_source* value,const NativeHandles::Object& entry) {
        const auto type=value->GetType();
        if (!type || std::strcmp(type,"MIDI"))
          throw Error("NATIVE_UNAVAILABLE","Secondary attachment requires MIDI take sources");
        const auto parent=task.handles.objects.find(entry.parent);
        if (parent==task.handles.objects.end() || parent->second.type!="MediaItem_Take*")
          throw Error("NATIVE_UNAVAILABLE","Secondary attachment requires project-owned MIDI take sources");
        return static_cast<MediaItem_Take*>(task.resolve(Json{{"handle",entry.parent}},"MediaItem_Take*"));
      };
      const auto entry_of=[&](const Json& handle) -> const NativeHandles::Object& {
        return task.handles.objects.at(handle.at("handle").get_ref<const std::string&>());
      };
      const auto editor_status=[](PCM_source* value) {
        return value->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,nullptr,nullptr,nullptr);
      };
      const auto sourceTake=take_of(source,source_entry->second);
      const auto primary=list ? source : static_cast<PCM_source*>(task.resolve(args[3],"PCM_source*"));
      if (!list && primary==source) invalid("The primary and secondary sources must differ");
      const auto primaryTake=list ? sourceTake : take_of(primary,entry_of(args[3]));
      const auto active=reinterpret_cast<decltype(sdk_MIDIEditor_GetActive)>(task.host.native_function("MIDIEditor_GetActive"));
      const auto editor_take=reinterpret_cast<decltype(sdk_MIDIEditor_GetTake)>(task.host.native_function("MIDIEditor_GetTake"));
      bool move=false,share=false;
      if (!list && args.size()==5) {
        const auto& options=args[4];
        if (!options.is_object() || options.size()!=1 || (!options.contains("move") && !options.contains("share")) ||
            !options.begin().value().is_boolean())
          invalid("Expected either {move: boolean} or {share: boolean}");
        move=options.value("move",false);
        share=options.value("share",false);
      }
      const auto focused=active ? active() : nullptr;
      auto editor=focused;
      if (!editor_take || !editor || editor_take(editor)!=primaryTake) {
        editor=nullptr;
        if ((move || share) && focused && editor_take && editor_status(primary)==1) {
          for (auto peer:midi_editor_peers(focused)) {
            task.check();
            if (editor_take(peer)!=primaryTake) continue;
            if (editor) throw Error("NATIVE_UNAVAILABLE","Multiple MIDI editors match the destination take");
            editor=peer;
          }
        }
        if (!editor)
          throw Error("NATIVE_UNAVAILABLE","The destination MIDI editor could not be verified");
      }
      if (!list) {
        const int status=editor_status(source);
        if (!move && !share && status!=0)
          throw Error("NATIVE_UNAVAILABLE","Close the secondary source's current editor association before attaching it");
        const auto attach=[&]{return source->Extended(operation,primary,nullptr,nullptr);};
        if (!move && !share) {
          result=task.interact(attach);
          break;
        }
        if (status!=0 && status!=2)
          throw Error("NATIVE_UNAVAILABLE","Only detached and secondary MIDI take sources can be moved");
        const auto enumerate=reinterpret_cast<decltype(sdk_MIDIEditor_EnumTakes)>(
          task.host.native_function("MIDIEditor_EnumTakes"));
        const auto get=reinterpret_cast<decltype(sdk_GetMediaItemTake_Source)>(
          task.host.native_function("GetMediaItemTake_Source"));
        const auto validate=reinterpret_cast<decltype(sdk_ValidatePtr2)>(task.host.native_function("ValidatePtr2"));
        if (!enumerate || !get || !validate)
          throw Error("NATIVE_UNAVAILABLE","MIDI take sources and editor membership cannot be validated");
        const auto project=static_cast<ReaProject*>(task.project);
        const auto still_owned=[&](MediaItem_Take* take,PCM_source* value) {
          return validate(project,take,"MediaItem_Take*") && get(take)==value;
        };
        const auto contains_source=[&](HWND window) {
          for (int i=0;i<4096;++i) {
            task.check();
            const auto take=enumerate(window,i,false);
            if (!take) return false;
            if (take==sourceTake) return true;
          }
          throw Error("NATIVE_UNAVAILABLE","MIDI editor membership exceeds the verification limit");
        };
        const auto peer_count=[&] {
          int count=0;
          for (auto peer:midi_editor_peers(editor)) if (contains_source(peer)) ++count;
          return count;
        };
        const bool in_target=contains_source(editor);
        const int elsewhere=peer_count();
        if (share) {
          if (status!=2 || in_target || elsewhere!=1 || editor_status(primary)!=1 ||
              !still_owned(sourceTake,source) || !still_owned(primaryTake,primary))
            throw Error("NATIVE_UNAVAILABLE","Sharing requires a secondary take in exactly one other editor");
          for (const auto& entry:temporary_midi_takes)
            if (auto temp=entry.lock(); temp && (temp->take==sourceTake || temp->take==primaryTake))
              throw Error("NATIVE_UNAVAILABLE","Temporary MIDI takes cannot be shared across editors");
          result=task.interact(attach);
          break;
        }
        if (elsewhere+(in_target ? 1 : 0)>1 || (status==0 && (in_target || elsewhere))
            || (status==2 && !in_target && !elsewhere))
          throw Error("NATIVE_UNAVAILABLE","The source's editor membership is ambiguous");
        bool detached=false,attached=status==2 && in_target;
        if (!attached) {
          if (status==2) {
            task.interact([&]{source->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,opaque(1),nullptr,nullptr);});
            task.check();
            detached=still_owned(sourceTake,source) && editor_status(source)==0;
          }
          const auto target_live=[&] {
            const bool live=editor==focused ? active()==editor : IsWindow(editor)!=FALSE;
            return live && still_owned(primaryTake,primary) && editor_take(editor)==primaryTake;
          };
          if ((status==0 || detached) && target_live() && still_owned(sourceTake,source) &&
              !contains_source(editor) && peer_count()==0) {
            task.interact(attach);
            task.check();
            attached=target_live() && still_owned(sourceTake,source) && editor_status(source)==2 &&
              contains_source(editor) && peer_count()==0;
          }
        }
        result=attached ? 1 : 0;
        out={{"detached",detached},{"attached",attached}};
        break;
      }

      const auto& handles=args[3];
      if (!handles.is_array() || handles.size()>task.handles.objects.size())
        invalid("Expected a list of secondary MIDI take sources");
      int close=0;
      if (args.size()==5 && !args[4].is_null())
        close=args[4].is_boolean() ? args[4].get<bool>() : integer(args[4],0,1);
      if (handles.empty() && !close) invalid("An empty secondary source list requires closeUnlisted");
      const auto enumerate=reinterpret_cast<decltype(sdk_MIDIEditor_EnumTakes)>(task.host.native_function("MIDIEditor_EnumTakes"));
      if (!enumerate) throw Error("NATIVE_UNAVAILABLE","MIDI editor membership cannot be validated");
      std::set<MediaItem_Take*> currentTakes;
      for (int i=0; i<4096; ++i) {
        task.check();
        const auto take=enumerate(editor,i,false);
        if (!take) break;
        currentTakes.insert(take);
      }
      if (handles.empty()) {
        const auto get=reinterpret_cast<decltype(sdk_GetMediaItemTake_Source)>(
          task.host.native_function("GetMediaItemTake_Source"));
        const auto validate=reinterpret_cast<decltype(sdk_ValidatePtr2)>(task.host.native_function("ValidatePtr2"));
        if (!get || !validate) throw Error("NATIVE_UNAVAILABLE","Secondary MIDI sources cannot be validated");
        const auto project=static_cast<ReaProject*>(task.project);
        const auto live_source=[&](MediaItem_Take* take) {
          return validate(project,take,"MediaItem_Take*") ? get(take) : nullptr;
        };
        const auto same_editor=[&] {return active()==editor && editor_take(editor)==primaryTake;};
        std::set<MediaItem_Take*> otherEditorTakes;
        for (auto peer:midi_editor_peers(editor)) {
          for (int i=0;i<4096;++i) {
            task.check();
            const auto item=enumerate(peer,i,false);
            if (!item) break;
            otherEditorTakes.insert(item);
          }
        }
        std::vector<std::pair<MediaItem_Take*,PCM_source*>> secondaries;
        for (auto* take:currentTakes) {
          if (take==primaryTake || otherEditorTakes.count(take)) continue;
          if (auto* value=live_source(take); value && editor_status(value)==2)
            secondaries.emplace_back(take,value);
        }
        int closed=0;
        for (auto [take,value]:secondaries) {
          task.check();
          if (!same_editor()) break;
          if (live_source(take)!=value) continue;
          const auto type=value->GetType();
          if (!type || std::strcmp(type,"MIDI") || editor_status(value)!=2) continue;
          bool member=false;
          for (int i=0; i<4096; ++i) {
            const auto entry=enumerate(editor,i,false);
            if (!entry || (member=entry==take)) break;
          }
          if (!member) continue;
          task.interact([&]{value->Extended(PCM_SOURCE_EXT_ISOPENEDITOR,opaque(1),nullptr,nullptr);});
          task.check();
          if (live_source(take)==value && editor_status(value)==0) ++closed;
        }
        Json remaining=nullptr;
        if (same_editor()) {
          int count=0;
          for (int i=0; i<4096; ++i) {
            const auto take=enumerate(editor,i,false);
            if (!take) {
              remaining=count;
              break;
            }
            if (take==primaryTake) continue;
            const auto value=live_source(take);
            if (!value || editor_status(value)==2) ++count;
          }
        }
        result=remaining==0 ? 1 : 0;
        out={{"closed",closed},{"remaining",std::move(remaining)}};
        break;
      }
      std::set<PCM_source*> unique;
      std::vector<PCM_source*> sources;
      sources.reserve(handles.size());
      for (const auto& handle:handles) {
        auto* value=static_cast<PCM_source*>(task.resolve(handle,"PCM_source*"));
        if (value==primary || !unique.insert(value).second)
          invalid("Secondary MIDI sources must be distinct and must exclude the primary source");
        const auto take=take_of(value,entry_of(handle));
        const auto status=editor_status(value);
        if (status!=0 && (status!=2 || !currentTakes.count(take)))
          throw Error("NATIVE_UNAVAILABLE","A secondary MIDI source belongs to another editor");
        sources.push_back(value);
      }
      const auto count=opaque(static_cast<int>(sources.size()));
      result=task.interact([&]{return source->Extended(operation,sources.data(),count,opaque(close));});
      break;
    }
    case PCM_SOURCE_EXT_ISOPENEDITOR: {
      if (args.size()>5 || (args.size()==5 && !args[4].is_null()))
        invalid("Expected an optional editor close selector and optional null flags output");
      const bool has_mode=args.size()>=4 && !args[3].is_null();
      if (args.size()==5 && !has_mode) invalid("Expected an editor mode before the flags output");
      const int close=has_mode ? integer(args[3],0,1) : 0;
      if (close && (task.access&18)!=18)
        throw Error("PERMISSION_DENIED","Closing a source editor requires write and host UI access");
      int flags=0;
      const bool read_flags=args.size()==3 || (has_mode && args.size()==4);
      const auto invoke=[&]{return source->Extended(operation,opaque(close),read_flags ? &flags : nullptr,nullptr);};
      result=close ? task.interact(invoke) : invoke();
      if (read_flags) out={{"flags",flags},{"hidden",(flags&1)!=0}};
      break;
    }
    case PCM_SOURCE_EXT_SETEDITORGRID: {
      if (args.size()!=6) invalid("Expected a MIDI grid division, swing mode and swing amount");
      if (!(task.access&2)) throw Error("PERMISSION_DENIED","Updating the source editor grid requires write access");
      double division=finite(args[3]),swing=finite(args[5]);
      int mode=integer(args[4],INT32_MIN,INT32_MAX);
      if (division<=0) invalid("Expected a positive MIDI grid division");
      result=task.interact([&]{return source->Extended(operation,&division,&mode,&swing);});
      break;
    }
    case PCM_SOURCE_EXT_GETSETMIDICHANFILTER: {
      if (args.size()>4) invalid("Expected an optional MIDI channel mask");
      if (args.size()==4) {
        if (!(task.access&2)) throw Error("NATIVE_DENIED","Native write access is required");
        int mask=integer(args[3],INT32_MIN,INT32_MAX);
        result=source->Extended(operation,&mask,opaque(1),nullptr);
      } else {
        int mask=INT32_MIN;
        result=source->Extended(operation,&mask,nullptr,nullptr);
        if (mask!=INT32_MIN) out={{"mask",mask}};
        else {
          task.check();
          mask=INT32_MAX;
          result=source->Extended(operation,&mask,nullptr,nullptr);
          out={{"mask",mask==INT32_MAX ? Json(nullptr) : Json(mask)}};
        }
      }
      break;
    }
    case PCM_SOURCE_EXT_GETEDITORSTRING: {
      if (args.size()<4 || args.size()>5 || (args.size()==5 && !args[4].is_null()))
        invalid("Expected an editor index and optional null history output");
      const char* description=nullptr;
      int had_editor=0;
      const bool history=args.size()==4;
      result=source->Extended(operation,opaque(integer(args[3],0,1)),&description,history ? &had_editor : nullptr);
      task.check();
      out={{"description",module_text(description)},{"hadEditor",history ? Json(had_editor!=0) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETSUGGESTEDTEXT: {
      if (args.size()!=3) invalid("Expected a suggested source label selector");
      char* text=nullptr;
      result=source->Extended(operation,&text,nullptr,nullptr);
      task.check();
      out={{"text",module_text(text)}};
      break;
    }
    case PCM_SOURCE_EXT_GETNOTATIONSETTINGS: {
      if (args.size()!=4) invalid("Expected a notation selector from 0 to 2");
      const int what=integer(args[3],0,2);
      if (what==1) {
        int semitones=INT32_MIN;
        result=source->Extended(operation,opaque(what),&semitones,nullptr);
        out={{"semitones",semitones==INT32_MIN ? Json(nullptr) : Json(semitones)}};
        break;
      }
      const char* type=source->GetType();
      if (!type || std::strcmp(type,"MIDI")) throw Error("NATIVE_UNAVAILABLE","Notation map and clefs require a MIDI source");
      if (what==0) {
        // The MIDI source sets a borrowed double pointer and an element count.
        constexpr int capacity=native_buffer_capacity/sizeof(double);
        std::vector<double> values(capacity);
        int count=capacity;
        result=source->Extended(operation,nullptr,values.data(),&count);
        task.check();
        out={{"keySigMap",nullptr}};
        if (result>0) {
          const double* map=nullptr;
          std::memcpy(&map,values.data(),sizeof(map));
          if (count<0 || count>capacity || count%4 || (count && !map) ||
              std::any_of(values.begin()+1,values.end(),[](double value){return value!=0;}))
            throw Error("NATIVE_RESULT","Unrecognized MIDI key-map output");
          if (count && !copy_host_memory(map,values.data(),count*sizeof(double)))
            throw Error("NATIVE_RESULT","MIDI key-map storage is unreadable");
          Json copied=Json::array();
          for (int i=0;i<count;++i) {
            if (!std::isfinite(values[i])) throw Error("NATIVE_RESULT","Nonfinite MIDI key-map value");
            copied.push_back(values[i]);
          }
          out["keySigMap"]=std::move(copied);
        }
      } else {
        std::array<unsigned char,4096> top,bottom;
        const auto query=[&](unsigned char marker) {
          top.fill(marker);
          bottom.fill(marker);
          const int status=source->Extended(operation,opaque(what),top.data(),bottom.data());
          task.check();
          if (std::any_of(top.begin()+1,top.end(),[marker](auto byte){return byte!=marker;}) ||
              std::any_of(bottom.begin()+1,bottom.end(),[marker](auto byte){return byte!=marker;}))
            throw Error("NATIVE_RESULT","Unrecognized MIDI clef output");
          return status;
        };
        constexpr unsigned char first=0xa5,second=0x5a;
        result=query(first);
        const bool need_top=top[0]==first,need_bottom=bottom[0]==first;
        out={{"clef1",need_top ? Json(nullptr) : Json(top[0])},{"clef2",need_bottom ? Json(nullptr) : Json(bottom[0])}};
        if (result>0 && (need_top || need_bottom)) {
          ++task.calls;
          if (query(second)!=result) throw Error("NATIVE_RESULT","MIDI clef status changed while reading");
          if (need_top && top[0]!=second) out["clef1"]=top[0];
          if (need_bottom && bottom[0]!=second) out["clef2"]=bottom[0];
        }
      }
      break;
    }
    case PCM_SOURCE_EXT_WRITE_METADATA: {
      if (args.size()<5 || args.size()>6 || !args[4].is_array() || args[4].size()>256)
        invalid("Expected an output path, ordered metadata pairs and optional SDK flags 0 to 3");
      if ((task.access&(native_host_files|2))!=(native_host_files|2))
        throw Error("PERMISSION_DENIED","Writing source metadata requires write and host file access");
      const int flags=args.size()==6 ? integer(args[5],0,3) : 2;
      const auto& root=task.handles.app_root;
      auto path=app_path(root,string_arg(args[3]));
      bool same_path=false;
      if (!(flags&2)) {
        // The decoder may edit the input even when given a different output path.
        if (!contract || !contract->file_source || contract->snapshot || contract->transferred ||
            source_resource->second.get()!=source || source->GetSource())
          throw Error("NATIVE_UNAVAILABLE","In-place metadata requires an owned file source");
        const char* filename=source->GetFileName();
        if (!filename || !*filename) invalid("Expected a file-backed source");
        const auto input=fs::u8path(filename);
        const auto local=app_path(root,input.lexically_relative(root).generic_u8string());
        if (fs::u8path(local)!=input || !fs::is_regular_file(fs::symlink_status(input)) ||
            fs::hard_link_count(input)!=1)
          invalid("In-place metadata requires a regular file with a single link inside the app directory");
        same_path=fs::u8path(path)==input;
      }
      if (!same_path && fs::symlink_status(fs::u8path(path)).type()!=fs::file_type::not_found)
        invalid("Source metadata output must be a new file");
      std::vector<std::string> fields;
      fields.reserve(args[4].size()*2);
      size_t bytes=0;
      for (const auto& entry:args[4]) {
        if (!entry.is_array() || entry.size()!=2) invalid("Expected a metadata key and value pair");
        const auto& key=string_arg(entry[0]);
        const auto& value=string_arg(entry[1]);
        bytes+=key.size()+value.size()+2;
        if (key.empty() || bytes>native_buffer_capacity) invalid("Invalid metadata key or extent");
        fields.push_back(key);
        fields.push_back(value);
      }
      std::vector<char*> pointers;
      pointers.reserve(fields.size()+1);
      for (auto& field:fields) pointers.push_back(field.data());
      pointers.push_back(nullptr);
      result=source->Extended(operation,path.data(),pointers.data(),opaque(flags));
      if (result==2 && (flags&2)) throw Error("NATIVE_RESULT","Source updated in place despite the SDK no-in-place flag");
      out=Json::object();
      break;
    }
    case PCM_SOURCE_EXT_SETPREVIEWTEMPO: {
      if (args.size()!=4) invalid("Expected a preview tempo in BPM or zero for project tempo");
      if (!(task.access&2)) throw Error("PERMISSION_DENIED","Changing preview tempo requires write access");
      double bpm=native_preview_tempo(args[3]);
      result=source->Extended(operation,&bpm,nullptr,nullptr);
      out=Json::object();
      break;
    }
    case PCM_SOURCE_EXT_NOTIFYPREVIEWPLAYPOS: {
      if (args.size()!=4) invalid("Expected a preview position in seconds or null for stop");
      if (!(task.access&2)) throw Error("PERMISSION_DENIED","Preview notifications require write access");
      const bool stopped=args[3].is_null();
      double position=stopped ? 0 : finite(args[3]);
      result=source->Extended(operation,stopped ? nullptr : &position,nullptr,nullptr);
      out=Json::object();
      break;
    }
    case PCM_SOURCE_EXT_GETRAWMIDIEVENTS: {
      if (args.size()!=5 || !args[3].is_object()) invalid("Expected a MIDI transfer and RAWMIDI flags");
      project_midi(false);
      const auto& transfer=args[3];
      if (!transfer.contains("sampleRate") || !transfer.contains("frames") ||
          transfer.size()!=2+transfer.contains("start")+transfer.contains("bpm"))
        invalid("Expected sampleRate, frames, and optional start and bpm");
      const auto flags=integer(args[4],1,0xffff3);
      if (flags!=RAWMIDI_NOTESONLY && flags!=RAWMIDI_UNFILTERED && ((flags&15)!=RAWMIDI_CHANNELFILTER || !(flags>>4)))
        invalid("Invalid RAWMIDI flag or channel mask");
      PCM_source_transfer_t block{};
      block.nch=1;
      block.samplerate=integer(transfer.at("sampleRate"),1,768000);
      block.length=integer(transfer.at("frames"),1,65536);
      block.time_s=transfer.contains("start") ? finite(transfer.at("start")) : 0;
      block.force_bpm=transfer.contains("bpm") ? finite(transfer.at("bpm")) : 0;
      if (block.time_s<0 || block.force_bpm<0) invalid("Invalid MIDI start or BPM");
      std::vector<ReaSample> samples(block.length);
      block.samples=samples.data();
      const auto list=task.call("MIDI_eventlist_Create",Json::array(),false);
      if (list.is_null()) throw Error("NATIVE_UNAVAILABLE","REAPER did not allocate a MIDI event list");
      try {
        block.midi_events=static_cast<MIDI_eventlist*>(task.resolve(list,"MIDI_eventlist*"));
        result=source->Extended(operation,&block,opaque(flags),nullptr);
        if (block.midi_events->GetSize()>native_bulk_buffer_capacity)
          throw Error("NATIVE_RESULT","Raw MIDI exceeds the owned event-list extent");
        task.check();
        out={{"events",list}};
      } catch (...) {
        const auto& handle=list.at("handle").get_ref<const std::string&>();
        task.handles.resources.erase(handle);
        task.handles.objects.erase(handle);
        throw;
      }
      break;
    }
    case PCM_SOURCE_EXT_ENUMSLICES: {
      if (args.size()!=4 && (args.size()!=5 || args[4]!=true || args[3].is_null()))
        invalid("Expected a slice index, optional decoder request, or null for the count");
      const bool decoder=args.size()==5;
      if (decoder && (!contract || !contract->source_owned_slices))
        throw Error("NATIVE_UNAVAILABLE","The source has no slice decoder ownership declaration");
      const auto destroy=reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
      if (decoder && !destroy) throw Error("NATIVE_UNAVAILABLE","Slice decoder release is unavailable");
      if (decoder && (task.handles.resources.size()>=16 || task.handles.objects.size()>=4096))
        throw Error("HANDLE_LIMIT","Document resource limit reached");
      const bool count=args[3].is_null();
      int index=count ? 0 : integer(args[3],0,INT32_MAX);
      double bpm=0;
      REAPER_slice slice{};
      slice.flag=decoder ? 0 : 1;
      result=source->Extended(operation,&index,count ? nullptr : &slice,&bpm);
      std::shared_ptr<void> child;
      if (slice.m_sliceSrc) {
        if (!decoder || result<=0 || slice.m_sliceSrc==source ||
            std::any_of(task.handles.objects.begin(),task.handles.objects.end(),[&](const auto& entry) {
              return entry.second.address==slice.m_sliceSrc;
            })) throw Error("NATIVE_RESULT","The source did not transfer a fresh slice decoder");
        OwnedResource release{[destroy](void* value) { destroy(static_cast<PCM_source*>(value)); },{}};
        release.source_slice_decoder=true;
        child=std::shared_ptr<void>(slice.m_sliceSrc,std::move(release));
      }
      out={{"count",count ? Json(result) : Json(nullptr)},{"bpm",bpm>0 ? encode(bpm) : Json(nullptr)},
           {"offset",!count && result>0 ? encode(slice.m_beatSnapOffset) : Json(nullptr)}};
      if (decoder) {
        task.check();
        out["decoder"]=nullptr;
        if (result>0 && !child) throw Error("NATIVE_RESULT","The source did not return the requested slice decoder");
        if (child) {
          const auto key=external_token();
          out["decoder"]={{"handle",key}};
          task.handles.resources.emplace(key,std::move(child));
          task.handles.objects[key]={slice.m_sliceSrc,"PCM_source*",key};
        }
      }
      break;
    }
    case PCM_SOURCE_EXT_EXPORTTOFILE: {
      if (args.size()!=4) invalid("Expected a new MIDI output path");
      project_midi(false);
      constexpr int permissions=native_host_files|2;
      if ((task.access&permissions)!=permissions) throw Error("PERMISSION_DENIED","Exporting MIDI requires file and write access");
      auto path=app_path(task.handles.app_root,string_arg(args[3]));
      const auto file=fs::u8path(path);
      if ((file.extension()!=".mid" && file.extension()!=".midi") || fs::symlink_status(file).type()!=fs::file_type::not_found)
        invalid("Choose a new .mid or .midi file inside the app directory");
      result=task.interact([&] { return source->Extended(operation,path.data(),nullptr,nullptr); });
      out=Json::object();
      break;
    }
    case PCM_SOURCE_EXT_SETSIZE: {
      if (args.size()!=5 && (args.size()!=6 || args[5]!=true)) invalid("Expected start, end, and optional pooled edit opt-in");
      const bool pooled=args.size()==6;
      project_midi(true,pooled);
      double first=finite(args[3]), last=finite(args[4]);
      if (first>=last) invalid("Invalid MIDI source extent");
      result=source->Extended(operation,&first,&last,opaque(pooled ? 3 : 1));
      if (result>0) refresh_pool();
      out={{"start",encode(first)},{"end",encode(last)}};
      break;
    }
    case PCM_SOURCE_EXT_DELETEMIDINOTES: {
      if (args.size()<4 || args.size()>6 || (args.size()>=5 && !args[4].is_boolean()) ||
          (args.size()==6 && args[5]!=true))
        invalid("Expected minimum note length, optional trailing-only mode, and pooled opt-in");
      const auto take=project_midi(true,args.size()==6);
      double minimum=finite(args[3]);
      if (!(minimum>0)) invalid("Expected a positive minimum note length");
      const auto count=reinterpret_cast<decltype(sdk_MIDI_CountEvts)>(task.host.native_function("MIDI_CountEvts"));
      int before=0,after=0;
      if (!count || !count(take,&before,nullptr,nullptr)) throw Error("NATIVE_UNAVAILABLE","MIDI note count is unavailable");
      bool reported=false;
      result=source->Extended(operation,&minimum,opaque(args.size()>=5 && args[4]==true ? 1 : 0),&reported);
      if (!count(take,&after,nullptr,nullptr) || after<0 || after>before)
        throw Error("NATIVE_RESULT","Could not verify the remaining MIDI notes");
      if (before!=after) refresh_pool();
      out={{"reportedDeleted",reported},{"deletedNotes",before-after}};
      break;
    }
    case PCM_SOURCE_EXT_ADDMIDIEVENTS: {
      if (args.size()!=4 || !args[3].is_object()) invalid("Expected an owned event list and MIDI write timing");
      const auto& spec=args[3];
      if (!spec.contains("events") || !spec.contains("frames") || !spec.contains("sampleRate") ||
          spec.size()!=3+spec.contains("time")+spec.contains("itemTime")+spec.contains("playRate")+
            spec.contains("mode")+spec.contains("quantize")+spec.contains("pooled")+spec.contains("quantizeCutoff")+
            spec.contains("latency"))
        invalid("Invalid MIDI write descriptor");
      const int mode=integer(spec.value("mode",Json(-1)),-2,0x1ffff);
      if (mode>1 && mode<0x10000) invalid("Invalid MIDI overwrite mode or channel mask");
      if (spec.contains("pooled") && !spec.at("pooled").is_boolean()) invalid("Expected a boolean pooled opt-in");
      const bool pooled=spec.value("pooled",false);
      project_midi(true,pooled);
      midi_realtime_write_struct_t write{};
      const auto& events=spec.at("events");
      write.events=static_cast<MIDI_eventlist*>(task.resolve(events,"MIDI_eventlist*"));
      const auto size=write.events->GetSize();
      if (!task.handles.resources.count(events.at("handle").get<std::string>()) || size<0 ||
          size>native_bulk_buffer_capacity) invalid("Expected a bounded owned MIDI event list");
      write.length=integer(spec.at("frames"),1,native_bulk_buffer_capacity);
      write.srate=integer(spec.at("sampleRate"),1,768000);
      if (spec.contains("latency")) write.latency=finite(spec.at("latency"));
      write.global_time=spec.contains("time") ? finite(spec.at("time")) : 0;
      write.global_item_time=spec.contains("itemTime") ? finite(spec.at("itemTime")) : 0;
      write.item_playrate=spec.contains("playRate") ? finite(spec.at("playRate")) : 1;
      if (!(write.item_playrate>0)) invalid("Expected positive MIDI play rate");
      write.overwritemode=mode;
      std::array<unsigned int,48*4> active{};
      if (mode>=0) {
        std::array<bool,16*128> held{};
        for (int cursor=0,frame=0;cursor<size;) {
          const int previous=cursor;
          const auto* event=write.events->EnumItems(&cursor);
          if (!event || cursor<=previous || cursor>size || event->size<3 ||
              event->size>cursor-previous-static_cast<int>(offsetof(MIDI_event_t,midi_message)) || event->frame_offset<frame ||
              event->frame_offset>=write.length) invalid("Expected ordered MIDI events inside one write block");
          frame=event->frame_offset;
          if (!event->is_note()) continue;
          if (event->midi_message[1]>=128) invalid("Invalid MIDI note number");
          auto& playing=held[(event->midi_message[0]&15)*128+event->midi_message[1]];
          if (playing==event->is_note_on()) invalid("MIDI note pairs must be self-contained within one write block");
          playing=event->is_note_on();
        }
        if (std::any_of(held.begin(),held.end(),[](bool playing) { return playing; }))
          invalid("MIDI note pairs must be self-contained within one write block");
        if (mode>0) write.overwrite_actives=active.data();
      }
      midi_quantize_mode_t quant{};
      if (spec.contains("quantizeCutoff")) {
        write.do_not_quantize_past_sec=finite(spec.at("quantizeCutoff"));
        if (write.do_not_quantize_past_sec<0 || (mode<=0 && !spec.contains("quantize")))
          invalid("Expected a nonnegative cutoff in seconds with quantization or replacement");
      }
      if (spec.contains("quantize")) {
        if (mode<0) invalid("MIDI write quantization requires overdub or replacement");
        const auto& options=spec.at("quantize");
        if (options.is_object()) {
          if (!options.contains("quantamt") || options.size()!=1+options.contains("movemode")+options.contains("sizemode")+
              options.contains("quantstrength")+options.contains("swingamt")+options.contains("range_min")+options.contains("range_max"))
            invalid("Expected a QN grid and supported MIDI quantization fields");
          quant=midi_quantization(options,true);
        } else {
          quant.doquant=true;
          quant.quantamt=finite(options);
          if (!(quant.quantamt>0)) invalid("Expected a positive quantization grid in quarter notes");
          quant.quantstrength=100;
          quant.range_max=100;
        }
      }
      result=source->Extended(operation,&write,quant.doquant ? &quant : nullptr,nullptr);
      if (result>0) refresh_pool();
      out=Json::object();
      break;
    }
    case PCM_SOURCE_EXT_GETASSOCIATED_RPP: {
      if (args.size()!=3) invalid("Expected an associated project selector");
      if (!(task.access&native_host_files)) throw Error("PERMISSION_DENIED","Associated project paths require host file access");
      char* path=nullptr;
      result=source->Extended(operation,&path,nullptr,nullptr);
      out={{"path",result>0 ? utf8(path,native_buffer_capacity) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETMETADATA: {
      if (args.size()!=5) invalid("Expected a metadata key and byte capacity");
      auto key=string_arg(args[3]);
      const int capacity=integer(args[4],1,native_buffer_capacity);
      std::vector<char> value(capacity);
      result=source->Extended(operation,key.data(),value.data(),opaque(capacity));
      out={{"value",result>0 ? utf8(value.data(),value.size()) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_ENUMMETADATA: {
      if (args.size()!=4) invalid("Expected a metadata index");
      const char *key=nullptr,*value=nullptr;
      result=source->Extended(operation,opaque(integer(args[3],0,INT32_MAX)),&key,&value);
      out={{"key",result>0 ? utf8(key,native_buffer_capacity) : Json(nullptr)},
           {"value",result>0 ? utf8(value,native_buffer_capacity) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETINFOSTRING: {
      if (args.size()!=4) invalid("Expected a source info byte capacity");
      const int capacity=integer(args[3],1,native_buffer_capacity);
      std::vector<char> value(capacity);
      result=source->Extended(operation,value.data(),opaque(capacity),nullptr);
      out={{"value",result>0 ? utf8(value.data(),value.size()) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_SHOWMIDIPREVIEW: {
      if (args.size()!=4) invalid("Expected a MIDI event list or null for scoped stop");
      if ((task.access&18)!=18)
        throw Error("PERMISSION_DENIED","Audition requires write and host UI access");
      if (args[3].is_null() && !contract) {
        project_midi(false);
        result=task.interact([&]{return source->Extended(operation,nullptr,nullptr,nullptr);});
        break;
      }
      HWND editor=nullptr;
      if (!contract) {
        const auto take=project_midi(false);
        const auto active=reinterpret_cast<decltype(sdk_MIDIEditor_GetActive)>(task.host.native_function("MIDIEditor_GetActive"));
        const auto enumerate=reinterpret_cast<decltype(sdk_MIDIEditor_EnumTakes)>(task.host.native_function("MIDIEditor_EnumTakes"));
        const auto contains=[&](HWND window) {
          for (int i=0;i<4096;++i) {
            task.check();
            const auto member=enumerate(window,i,false);
            if (!member) return false;
            if (member==take) return true;
          }
          throw Error("NATIVE_UNAVAILABLE","MIDI editor membership exceeds the verification limit");
        };
        editor=active ? active() : nullptr;
        if (!editor || !enumerate || !contains(editor))
          throw Error("NATIVE_UNAVAILABLE","Audition requires a take in the active MIDI editor");
        for (auto other:midi_editor_peers(editor))
          if (contains(other)) throw Error("NATIVE_UNAVAILABLE","The audition take belongs to multiple editors");
      } else if (!contract->source_midi_preview || contract->transferred || source_resource->second.get()!=source)
        throw Error("NATIVE_UNAVAILABLE","This owned PCM source did not declare a MIDI preview contract");
      auto* events=args[3].is_null() ? nullptr : static_cast<MIDI_eventlist*>(task.resolve(args[3],"MIDI_eventlist*"));
      task.check();
      if (contract && contract->source_midi_preview==REAWEB_SOURCE_MIDI_PREVIEW_COPY_V1) {
        result=source->Extended(operation,events,nullptr,nullptr);
        break;
      }
      if (contract) contract->poll_preview_completion(*source);
      if (!events) {
        if (!contract) invalid("Expected a MIDI event list");
        result=source->Extended(operation,nullptr,nullptr,nullptr);
        if (result<=0 && contract->preview_events)
          throw Error("RESOURCE_BUSY","The PCM source has not released its audition list");
        contract->preview_events.reset();
        break;
      }
      const auto make=reinterpret_cast<decltype(sdk_MIDI_eventlist_Create)>(task.host.native_function("MIDI_eventlist_Create"));
      const auto destroy=reinterpret_cast<decltype(sdk_MIDI_eventlist_Destroy)>(task.host.native_function("MIDI_eventlist_Destroy"));
      if (!make || !destroy) throw Error("NATIVE_UNAVAILABLE","Host MIDI event list allocation is unavailable");
      std::shared_ptr<MIDI_eventlist> copy(make(),destroy);
      if (!copy) throw Error("NATIVE_RESOURCE","Could not allocate a private audition list");
      std::size_t bytes=0;
      for (int cursor=0;cursor<events->GetSize();) {
        task.check();
        const int previous=cursor;
        auto* event=events->EnumItems(&cursor);
        if (!event || cursor<=previous || event->size<1 || event->size>native_buffer_capacity)
          throw Error("NATIVE_RESULT","Invalid audition event list");
        bytes+=sizeof(MIDI_event_t)+event->size;
        if (bytes>native_buffer_capacity) throw Error("HANDLE_LIMIT","The audition event list exceeds its private copy budget");
        copy->AddItem(event);
      }
      if (editor) {
        auto& held=editor_auditions[editor];
        if (held.lists.size()>=2048 || held.bytes+bytes>native_document_buffer_budget)
          throw Error("HANDLE_LIMIT","Close the MIDI editor to retire its audition lists");
        held.lists.push_back(copy);
        held.bytes+=bytes;
        result=task.interact([&]{return source->Extended(operation,copy.get(),nullptr,nullptr);});
        break;
      }
      if (contract->preview_events && source->Extended(operation,nullptr,nullptr,nullptr)<=0)
        throw Error("RESOURCE_BUSY","The PCM source has not released its audition list");
      const bool reports_completion=contract->source_midi_preview==REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1;
      if (reports_completion) {
        if (contract->preview_generation==UINT64_MAX) throw Error("HANDLE_LIMIT","Audition generation exhausted");
        ++contract->preview_generation;
        if (!contract->preview_scheduled) {
          pending_preview_completion.emplace_back(source_resource->second);
          contract->preview_scheduled=true;
        }
      }
      contract->preview_events=std::move(copy);
      result=source->Extended(operation,contract->preview_events.get(),
        reports_completion ? &contract->preview_generation : nullptr,nullptr);
      break;
    }
    case PCM_SOURCE_EXT_SETITEMCONTEXT: {
      if (args.size()!=5) invalid("Expected a live project item and its take");
      if (!(task.access&2)) throw Error("PERMISSION_DENIED","Setting source context requires write access");
      const auto resource=task.handles.resources.find(token);
      const auto owner=resource==task.handles.resources.end() ? nullptr : std::get_deleter<OwnedResource>(resource->second);
      if (!owner || !owner->source_item_context || resource->second.get()!=source)
        throw Error("NATIVE_UNAVAILABLE","This owned PCM source did not declare synchronous item context");
      const auto item=static_cast<MediaItem*>(task.resolve(args[3],"MediaItem*"));
      const auto take=static_cast<MediaItem_Take*>(task.resolve(args[4],"MediaItem_Take*"));
      const auto take_item=reinterpret_cast<decltype(sdk_GetMediaItemTake_Item)>(task.host.native_function("GetMediaItemTake_Item"));
      if (!take_item) throw Error("NATIVE_UNAVAILABLE","The host cannot verify take ownership");
      if (take_item(take)!=item) invalid("The take does not belong to the item");
      task.check();
      result=source->Extended(operation,item,take,nullptr);
      break;
    }
    case PCM_SOURCE_EXT_GETITEMCONTEXT: {
      if (args.size()!=3) invalid("Expected a PCM source item-context selector");
      MediaItem* item=nullptr;
      MediaItem_Take* take=nullptr;
      MediaTrack* track=nullptr;
      result=source->Extended(operation,&item,&take,&track);
      const auto validate=reinterpret_cast<decltype(sdk_ValidatePtr2)>(task.host.native_function("ValidatePtr2"));
      const auto project=static_cast<ReaProject*>(task.project);
      const auto object=[&](void* ptr,const char* type) -> Json {
        return ptr && validate && validate(project,ptr,type) ? task.handle(ptr,type) : Json(nullptr);
      };
      out={{"item",object(item,"MediaItem*")},{"take",object(take,"MediaItem_Take*")},{"track",object(track,"MediaTrack*")}};
      break;
    }
    case PCM_SOURCE_EXT_GETTITLE: {
      if (args.size()!=3) invalid("Expected a PCM source title selector");
      char* title=nullptr;
      result=source->Extended(operation,&title,nullptr,nullptr);
      out={{"title",result>0 ? utf8(title,native_buffer_capacity) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETBITRATE: {
      if (args.size()!=3) invalid("Expected a PCM source bitrate selector");
      double bitrate=0;
      result=source->Extended(operation,&bitrate,nullptr,nullptr);
      out={{"bitrate",result>0 ? encode(bitrate) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETNTRACKS: {
      if (args.size()!=3) invalid("Expected a PCM source track count selector");
      int channel_mask=0;
      result=source->Extended(operation,&channel_mask,nullptr,nullptr);
      out={{"channelMask",result>0 ? Json(channel_mask) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_ENUMTEMPOMAP: {
      if (args.size()!=4) invalid("Expected a PCM source tempo change index");
      REAPER_tempochg change{};
      result=source->Extended(operation,opaque(integer(args[3],0,INT32_MAX)),&change,nullptr);
      out={{"change",result>0 ? Json{{"time",encode(change.timepos)},{"qn",encode(change.qnpos)},
            {"bpm",encode(change.bpm)},{"numerator",change.tsnum},{"denominator",change.tsdenom},
            {"linear",(change.flag&1)!=0}} : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETNOTERANGE: {
      if (args.size()!=3) invalid("Expected a PCM source note range selector");
      int low=0, high=0;
      result=source->Extended(operation,&low,&high,nullptr);
      out={{"low",result>0 ? Json(low) : Json(nullptr)},{"high",result>0 ? Json(high) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETGUID: {
      if (args.size()!=3) invalid("Expected a PCM source GUID selector");
      GUID id{};
      result=source->Extended(operation,&id,nullptr,nullptr);
      out={{"guid",result>0 ? guid_value(task,&id) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETHASH: {
      if (args.size()!=3) invalid("Expected a PCM source hash selector");
      uint64_t hash=0;
      result=source->Extended(operation,&hash,nullptr,nullptr);
      out={{"hash",result>0 ? Json(std::to_string(hash)) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_HASMIDI: {
      if (args.size()!=3) invalid("Expected a PCM source MIDI presence selector");
      double offset=0;
      result=source->Extended(operation,&offset,nullptr,nullptr);
      out={{"offset",result>0 ? encode(offset) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_COUNTMIDIEVTS: {
      if (args.size()!=3) invalid("Expected a PCM source MIDI count selector");
      int notes=0, cc=0, text=0;
      result=source->Extended(operation,&notes,&cc,&text);
      out={{"notes",result>0 ? Json(notes) : Json(nullptr)},{"cc",result>0 ? Json(cc) : Json(nullptr)},
           {"text",result>0 ? Json(text) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_PPQCONVERT: {
      if (args.size()!=5) invalid("Expected a source position and PPQ conversion mode");
      double position=finite(args[3]);
      result=source->Extended(operation,&position,opaque(integer(args[4],0,4)),nullptr);
      out={{"position",result>0 ? encode(position) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETGRIDINFO: {
      if (args.size()!=3) invalid("Expected a source MIDI grid selector");
      double grid=0, swing=0, note_length=0;
      result=source->Extended(operation,&grid,&swing,&note_length);
      out={{"grid",result>0 ? encode(grid) : Json(nullptr)},{"swing",result>0 ? encode(swing) : Json(nullptr)},
           {"noteLength",result>0 ? encode(note_length) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETPOOLEDMIDIID2: {
      if (args.size()!=3) invalid("Expected a pooled MIDI source selector");
      GUID guid{};
      int users=0;
      MediaItem_Take* first=nullptr;
      result=source->Extended(operation,&guid,&users,&first);
      const auto validate=reinterpret_cast<decltype(sdk_ValidatePtr2)>(task.host.native_function("ValidatePtr2"));
      out={{"guid",result>0 ? guid_value(task,&guid) : Json(nullptr)},{"users",result>0 ? Json(users) : Json(nullptr)},
           {"firstTake",result>0 && first && validate && validate(static_cast<ReaProject*>(task.project),first,"MediaItem_Take*")
                          ? task.handle(first,"MediaItem_Take*") : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_NOAUDIO: {
      if (args.size()>4 || (args.size()==4 && !args[3].is_null()))
        invalid("Expected no argument or null for the optional audio-only output");
      int audio_only=0;
      const bool query_audio_only=args.size()==3;
      result=source->Extended(operation,query_audio_only ? &audio_only : nullptr,nullptr,nullptr);
      out={{"audioOnly",query_audio_only ? Json(audio_only!=0) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETIMAGE: {
      if (args.size()>4) invalid("Expected an optional approximate image size");
      const char* type=source->GetType();
      const char* filename=source->GetFileName();
      auto extension=filename ? fs::u8path(filename).extension().u8string() : std::string();
      std::transform(extension.begin(),extension.end(),extension.begin(),
        [](unsigned char c){return static_cast<char>(std::tolower(c));});
      if (!type || std::strcmp(type,"VIDEO") || (extension!=".png" && extension!=".jpg" && extension!=".jpeg"))
        throw Error("NATIVE_UNAVAILABLE","Source image ownership is verified only for PNG and JPEG still images");
      int hint=0;
      if (args.size()==4 && !args[3].is_null()) {
        const int w=bounded_field(args[3],"width",1,native_bitmap_extent);
        const int h=bounded_field(args[3],"height",1,native_bitmap_extent);
        hint=(w<<16)|h;
      }
      const auto create=reinterpret_cast<decltype(sdk_LICE_CreateBitmap)>(task.host.native_function("LICE_CreateBitmap"));
      const auto destroy=reinterpret_cast<decltype(sdk_LICE__Destroy)>(task.host.native_function("LICE__Destroy"));
      const auto width=reinterpret_cast<decltype(sdk_LICE__GetWidth)>(task.host.native_function("LICE__GetWidth"));
      const auto height=reinterpret_cast<decltype(sdk_LICE__GetHeight)>(task.host.native_function("LICE__GetHeight"));
      const auto blit=reinterpret_cast<decltype(sdk_LICE_Blit)>(task.host.native_function("LICE_Blit"));
      if (!create || !destroy || !width || !height || !blit)
        throw Error("NATIVE_UNAVAILABLE","Host bitmap copy is unavailable");
      LICE_IBitmap* image=nullptr;
      result=source->Extended(operation,&image,hint ? &hint : nullptr,nullptr);
      task.check();
      if (result<=0 || !image) {
        out={{"bitmap",nullptr},{"width",nullptr},{"height",nullptr}};
        break;
      }
      // The still-image decoder can reuse a module-owned bitmap for different sources.
#ifdef _WIN32
      MEMORY_BASIC_INFORMATION memory{};
      if (!VirtualQuery(image,&memory,sizeof(memory)) || memory.State!=MEM_COMMIT || memory.Type!=MEM_IMAGE ||
          (memory.Protect!=PAGE_READWRITE && memory.Protect!=PAGE_READONLY && memory.Protect!=PAGE_WRITECOPY))
        throw Error("NATIVE_UNAVAILABLE","Source bitmap storage is not verified");
#else
      Dl_info module{};
      if (!dladdr(image,&module) || !module.dli_fbase)
        throw Error("NATIVE_UNAVAILABLE","Source bitmap storage is not verified");
#endif
      const int w=width(image),h=height(image);
      if (w<1 || h<1 || w>native_bitmap_extent || h>native_bitmap_extent)
        throw Error("NATIVE_RESULT","Source bitmap exceeds the supported extent");
      if (task.handles.resources.size()>=16 || task.handles.objects.size()>=4096)
        throw Error("HANDLE_LIMIT","Document resource limit reached");
      auto* copy=create(0,w,h);
      if (!copy) throw Error("NATIVE_RESULT","Could not allocate a source bitmap copy");
      std::shared_ptr<LICE_IBitmap> owned(copy,destroy);
      blit(copy,image,0,0,0,0,w,h,1,0);
      task.check();
      const auto bitmap_token=external_token();
      out={{"bitmap",{{"handle",bitmap_token}}},{"width",w},{"height",h}};
      task.handles.objects.emplace(bitmap_token,NativeHandles::Object{copy,"LICE_IBitmap*",bitmap_token});
      try { task.handles.resources.emplace(bitmap_token,std::move(owned)); }
      catch (...) { task.handles.objects.erase(bitmap_token); throw; }
      break;
    }
    case PCM_SOURCE_EXT_WANT_TRIM: {
      if (args.size()!=3) invalid("Expected a source trimming selector");
      INT64 samples=0;
      int start=0,end=0;
      result=source->Extended(operation,&samples,&start,&end);
      out={{"samples",result>0 ? Json(std::to_string(samples)) : Json(nullptr)},
           {"start",result>0 ? Json(start) : Json(nullptr)},{"end",result>0 ? Json(end) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETSCALE: {
      if (args.size()<4 || args.size()>5) invalid("Expected scale selector bits and an optional name capacity");
      const auto selector=reinterpret_cast<void*>(static_cast<uintptr_t>(uint32(args[3])));
      const int capacity=args.size()==5 ? integer(args[4],0,native_buffer_capacity) : 0;
      std::vector<char> name(capacity);
      result=source->Extended(operation,selector,capacity ? name.data() : nullptr,opaque(capacity));
      out={{"name",result>0 && capacity ? utf8(name.data(),name.size()) : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GET_LYRICS: {
      if (args.size()!=5) invalid("Expected a lyric capacity and SDK flags");
      const int capacity=integer(args[3],1,native_buffer_capacity);
      int length=capacity;
      std::vector<char> lyrics(capacity);
      result=source->Extended(operation,lyrics.data(),&length,opaque(integer(args[4],0,3)));
      if (length<0) throw Error("NATIVE_RESULT","Invalid source lyric length");
      out={{"lyrics",result>0 && length<=capacity ? utf8(lyrics.data(),lyrics.size()) : Json(nullptr)},{"bytes",length}};
      break;
    }
    case PCM_SOURCE_EXT_SET_LYRICS: {
      if (args.size()!=4) invalid("Expected MIDI lyric text");
      if (!(task.access&2)) throw Error("PERMISSION_DENIED","Updating source lyrics requires write access");
      auto lyrics=string_arg(args[3]);
      result=source->Extended(operation,lyrics.data(),nullptr,nullptr);
      out=Json::object();
      break;
    }
    case PCM_SOURCE_EXT_SET_IGNTEMPO: {
      if (args.size()!=4 || !args[3].is_object() || !args[3].contains("enabled") ||
          !args[3]["enabled"].is_boolean() || !args[3].contains("bpm"))
        invalid("Expected a PCM source tempo override with enabled, bpm, numerator and denominator");
      if (!(task.access&2)) throw Error("PERMISSION_DENIED","Updating source tempo requires write access");
      const auto& settings=args[3];
      const auto bpm=finite(settings["bpm"]);
      if (bpm<=0 || bpm>10000) invalid("Invalid source tempo override BPM");
      REAPER_pcmsrc_igntempo_info tempo{settings["enabled"].get<bool>(),
        integer(settings.value("flags",Json(0)),0,3),bpm,
        bounded_field(settings,"numerator",1,255),bounded_field(settings,"denominator",1,255)};
      result=source->Extended(operation,&tempo,nullptr,nullptr);
      out=Json::object();
      break;
    }
    case PCM_SOURCE_EXT_GET_IGNTEMPO: {
      if (args.size()!=3) invalid("Expected a PCM source tempo-override selector");
      REAPER_pcmsrc_igntempo_info tempo{};
      result=source->Extended(operation,&tempo,nullptr,nullptr);
      out={{"tempo",result>0 ? Json{{"enabled",tempo.enable_override!=0},{"flags",tempo.flags},
            {"bpm",encode(tempo.bpm)},{"numerator",tempo.measure_len},{"denominator",tempo.denom}} : Json(nullptr)}};
      break;
    }
    case PCM_SOURCE_EXT_GETLAPPING: {
      if (args.size()<4 || args.size()>5) invalid("Expected sample capacity and an optional document buffer");
      const bool managed=args.size()==5 && !args[4].is_null();
      const int capacity=integer(args[3],1,managed ? native_bulk_buffer_capacity/sizeof(ReaSample) : 8192);
      const auto destination=managed ? byte_buffer(task,args[4],capacity*sizeof(ReaSample)) : nullptr;
      std::vector<ReaSample> samples(capacity);
      result=source->Extended(operation,samples.data(),opaque(capacity),nullptr);
      task.check();
      if (result<0 || result>capacity) throw Error("NATIVE_RESULT","Invalid source lapping sample count");
      if (managed) {
        if (result) std::memcpy(destination->data(),samples.data(),result*sizeof(ReaSample));
        out={{"samples",args[4]}};
      } else {
        Json values=Json::array();
        for (int i=0;i<result;++i) values.push_back(encode(samples[i]));
        out={{"samples",std::move(values)}};
      }
      break;
    }
    case PCM_SOURCE_EXT_ISABNORMALAUDIO:
      if (args.size()!=3) invalid("Expected a source audio-export selector");
      result=source->Extended(operation,nullptr,nullptr,nullptr);
      out=Json::object();
      break;
    case PCM_SOURCE_EXT_GETBPMANDINFO:
    case PCM_SOURCE_EXT_GETSOURCETEMPO: {
      if (args.size()!=3) invalid("Expected a PCM source tempo selector");
      double bpm=0;
      if (operation==PCM_SOURCE_EXT_GETBPMANDINFO) {
        double offset=0;
        result=source->Extended(operation,&bpm,&offset,nullptr);
        out={{"bpm",result>0 ? encode(bpm) : Json(nullptr)},
             {"offset",result>0 ? encode(offset) : Json(nullptr)}};
      } else {
        int signature=0;
        double preview=0;
        result=source->Extended(operation,&bpm,&signature,&preview);
        out={{"bpm",result>0 ? encode(bpm) : Json(nullptr)},
             {"timeSignature",result>0 ? Json(signature) : Json(nullptr)},
             {"previewTempo",result>0 ? encode(preview) : Json(nullptr)}};
      }
      break;
    }
    case PCM_SOURCE_EXT_ENUMCUES_EX: {
      if (args.size()!=4) invalid("Expected a cue index");
      REAPER_cue cue{};
      result=source->Extended(operation,opaque(integer(args[3],0,INT32_MAX)),&cue,nullptr);
      out={{"cue",result>0 ? Json{{"id",cue.m_id},{"time",encode(cue.m_time)},{"endTime",encode(cue.m_endtime)},
           {"isRegion",cue.m_isregion},{"name",utf8(cue.m_name,native_buffer_capacity)},{"flags",cue.m_flags}} : Json(nullptr)}};
      break;
    }
    default:
      invalid("Unsupported typed PCM source operation");
    }
    task.check();
    return Json{{"returnValue",result},{"out",std::move(out)}};
  }
  const auto resource=task.handles.resources.find(token);
  if (resource==task.handles.resources.end()) throw Error("INVALID_HANDLE","Expected a live owned SDK interface");
  auto& object=task.handles.objects.at(token);
  if (object.type=="LICE_IBitmap*" && method=="SetAdvisoryScaling") {
    if (args.size()!=3) invalid("Expected a bitmap handle and an 8-bit fixed-point scale");
    if (!(task.access&2)) throw Error("PERMISSION_DENIED","Bitmap scaling requires write access");
    if (!object.system_bitmap) invalid("Advisory scaling requires a system bitmap");
    auto bitmap=static_cast<LICE_IBitmap*>(object.address);
    int scale=integer(args[2],0,1024);
    task.check();
    if (!bitmap->Extended(LICE_EXT_SET_ADVISORY_SCALING,&scale))
      throw Error("NATIVE_UNAVAILABLE","Host bitmap does not expose advisory scaling");
    return bitmap->Extended(LICE_EXT_GET_ADVISORY_SCALING,nullptr);
  }
  if (object.type=="LICE_IBitmap*" && method=="SetDrawingScale") {
    if (args.size()!=3) invalid("Expected a bitmap handle and an 8-bit fixed-point drawing scale");
    if (!(task.access&2)) throw Error("PERMISSION_DENIED","Bitmap scaling requires write access");
    if (!object.system_bitmap) invalid("Drawing scale requires a system bitmap");
    auto bitmap=static_cast<LICE_IBitmap*>(object.address);
    const int width=bitmap->getWidth(), height=bitmap->getHeight();
    if (width<1 || height<1) invalid("Drawing scale requires positive bitmap dimensions");
    int scale=integer(args[2],0,INT32_MAX);
    if (scale==256) scale=0;
    if (bitmap->Extended(LICE_EXT_GET_SCALING,nullptr)==scale) return scale;
    const auto reserved=check_bitmap_allocation(task,&object,width,height,true,scale);
    if (bitmap_physical_extent(width,scale)<1 || bitmap_physical_extent(height,scale)<1)
      invalid("Drawing scale leaves no physical bitmap pixels");
    task.check();
    const bool large=account_system_bitmap_allocation(task,reserved);
    ++object.revision;
    const auto apply=[&]{return bitmap->Extended(LICE_EXT_SET_SCALING,&scale);};
    if (!(large ? task.interact(apply) : apply()))
      throw Error("NATIVE_UNAVAILABLE","Host bitmap does not expose drawing scaling");
    object.bitmap_reserved_pixels=bitmap->getBits() ? reserved : 0;
    if (!bitmap->getBits()) throw Error("NATIVE_RESOURCE","Host could not allocate the scaled bitmap");
    return bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
  }
  if (object.type=="LICE_IBitmap*" && (method=="ReadPixels" || method=="WritePixels")) {
    const bool write=method=="WritePixels";
    if (args.size()!=(write ? 7 : 6)) invalid("Expected x, y, width and height, and pixels for a write");
    if (write && !(task.access&2)) throw Error("PERMISSION_DENIED","Bitmap writes require write access");
    const auto get=reinterpret_cast<decltype(sdk_LICE__GetBits)>(task.host.native_function("LICE__GetBits"));
    if (!get) throw Error("NATIVE_UNAVAILABLE","Host bitmap storage is unavailable");
    const auto bitmap=static_cast<LICE_IBitmap*>(object.address);
    const auto view=bitmap_pixels(task,bitmap,get(bitmap));
    const int x=integer(args[2],0,view.width-1), y=integer(args[3],0,view.height-1);
    const int width=integer(args[4],1,view.width-x), height=integer(args[5],1,view.height-y);
    if (width*height>8192) invalid("Pixel region exceeds 8192 values");
    std::vector<LICE_pixel> pixels;
    pixels.reserve(width*height);
    if (write) {
      if (!args[6].is_array() || args[6].size()!=static_cast<size_t>(width*height))
        invalid("Pixel count must equal width times height");
      for (const auto& pixel:args[6]) pixels.push_back(uint32(pixel));
      for (int row=0;row<height;++row) std::copy_n(pixels.begin()+row*width,width,view.row(y+row)+x);
      return nullptr;
    }
    for (int row=0;row<height;++row) {
      const auto begin=view.row(y+row)+x;
      pixels.insert(pixels.end(),begin,begin+width);
    }
    return pixels;
  }
  void* handle=resource->second.get();
  auto arity=[&](size_t n){ if (args.size()!=n+2) invalid("Incorrect SDK method argument count"); };
  auto block=[&](const Json& data,int channels) {
    if (!data.is_array() || data.size()>65536 || data.size()%channels) invalid("Invalid interleaved audio block");
    std::vector<double> samples;
    samples.reserve(data.size());
    for (const auto& sample:data) samples.push_back(finite(sample));
    return samples;
  };
  constexpr int dsp_values=65536, managed_dsp_values=native_bulk_buffer_capacity/sizeof(double);
  auto dsp_input=[&](const Json& data,int channels,int limit) {
    if (!data.is_object()) return block(data,channels);
    if (!data.contains("buffer") || !data.contains("samples") || data.size()!=2)
      invalid("Expected a document buffer and interleaved sample count");
    const int count=integer(data["samples"],0,limit);
    if (count%channels) invalid("Invalid interleaved audio block");
    const auto buffer=byte_buffer(task,data["buffer"],count*sizeof(double));
    std::vector<double> samples(count);
    if (count) std::memcpy(samples.data(),buffer->data(),count*sizeof(double));
    for (const double sample:samples) if (!std::isfinite(sample)) invalid("Expected finite samples in the document buffer");
    return samples;
  };
  auto dsp_output=[](std::vector<double>& samples,int frames,int channels,
                     const std::shared_ptr<std::vector<char>>& buffer,const Json& destination) -> Json {
    samples.resize(frames*channels);
    if (!buffer) return samples;
    if (!samples.empty()) std::memcpy(buffer->data(),samples.data(),samples.size()*sizeof(double));
    return Json{{"frames",frames},{"buffer",destination}};
  };
  auto positive=[&](size_t index) {
    double value=finite(args.at(index));
    if (value<=0) invalid("Expected a positive SDK parameter");
    return value;
  };
  auto opaque_integer=[](int value) { return reinterpret_cast<void*>(static_cast<intptr_t>(value)); };
  auto read_peaks=[&](auto* owner) {
    arity(1);
    Slot slot;
    peak_block(task,args[2],slot);
    owner->GetPeakInfo(&slot.peaks);
    task.check();
    return peak_result(slot);
  };
  auto write_planes=[&](int channels, auto write) {
    const int frames=integer(args[3],1,65536/channels);
    const int offset=integer(args[5],0,65535), spacing=integer(args[6],1,65536);
    const auto& input=args[2];
    const auto last=offset+int64_t(frames-1)*spacing;
    if (input.is_object()) {
      auto samples=dsp_input(input,channels,managed_dsp_values);
      const auto plane=samples.size()/static_cast<size_t>(channels);
      if (static_cast<uint64_t>(last)>=plane) invalid("Sample plane is shorter than the requested extent");
      std::vector<double*> pointers;
      pointers.reserve(channels);
      for (int channel=0;channel<channels;++channel) pointers.push_back(samples.data()+channel*plane);
      write(pointers.data(),frames,channels,offset,spacing);
      return;
    }
    if (!input.is_array() || input.size()!=static_cast<size_t>(channels)) invalid("Expected one sample array per channel");
    std::vector<std::vector<double>> planes;
    std::vector<double*> pointers;
    planes.reserve(channels);
    pointers.reserve(channels);
    for (const auto& data:input) {
      if (!data.is_array() || last>=static_cast<int64_t>(data.size()))
        invalid("Sample plane is shorter than the requested extent");
      planes.push_back(block(data,1));
      pointers.push_back(planes.back().data());
    }
    write(pointers.data(),frames,channels,offset,spacing);
  };
  if (object.type=="IReaperPitchShift*") {
    auto dsp=static_cast<IReaperPitchShift*>(handle);
    const auto clear_prepared=[&] {
      object.prepared=nullptr;
      object.prepared_frames=-1;
      object.pitch_input_buffer.clear();
    };
    if (object.prepared_frames>=0 && method!="BufferDone" && method!="Reset")
      invalid("Finish or reset the pending pitch-shifter block first");
    if (method=="Extended") {
      if (args.size()<3) invalid("Expected a pitch-shifter operation");
      const int operation=integer(args[2],0,INT32_MAX);
      switch (operation) {
      case REAPER_PITCHSHIFT_EXT_GETMINMAXPRODUCTS: {
        if (args.size()>6 || (args.size()==6 && !args[5].is_null()))
          invalid("The third product parameter must be omitted or null");
        const auto requested=[&](size_t index) {
          if (index>=args.size() || args[index].is_null()) return true;
          if (args[index]==Json{{"omit",true}}) return false;
          invalid("Expected null or {omit:true} for each product output");
        };
        double minimum=std::numeric_limits<double>::quiet_NaN();
        double maximum=std::numeric_limits<double>::quiet_NaN();
        const int status=dsp->Extended(operation,requested(3)?&minimum:nullptr,requested(4)?&maximum:nullptr,nullptr);
        return Json{{"returnValue",status},{"out",{
          {"minimum",status && std::isfinite(minimum) ? Json(minimum) : Json(nullptr)},
          {"maximum",status && std::isfinite(maximum) ? Json(maximum) : Json(nullptr)}
        }}};
      }
      case REAPER_PITCHSHIFT_EXT_GET_CHAN_LIMIT:
      case REAPER_PITCHSHIFT_EXT_WANT_OUTPUT_BPM:
        arity(1);
        return dsp->Extended(operation,nullptr,nullptr,nullptr);
      case REAPER_PITCHSHIFT_EXT_SET_OUTPUT_BPM: {
        arity(2);
        double bpm=positive(3);
        return dsp->Extended(operation,&bpm,nullptr,nullptr);
      }
      default: invalid("Unsupported typed pitch-shifter operation");
      }
    }
    if (method=="set_srate") { arity(1); dsp->set_srate(positive(2)); }
    else if (method=="set_nch") { arity(1); object.channels=integer(args[2],1,64); dsp->set_nch(object.channels); }
    else if (method=="set_shift") { arity(1); dsp->set_shift(positive(2)); }
    else if (method=="set_formant_shift") { arity(1); dsp->set_formant_shift(finite(args[2])); }
    else if (method=="set_tempo") { arity(1); dsp->set_tempo(positive(2)); }
    else if (method=="SetQualityParameter") { arity(1); dsp->SetQualityParameter(integer(args[2],-1,INT32_MAX)); }
    else if (method=="IsReset") { arity(0); return dsp->IsReset(); }
    else if (method=="Reset") { arity(0); dsp->Reset(); clear_prepared(); }
    else if (method=="FlushSamples") { arity(0); dsp->FlushSamples(); }
    else if (method=="GetBuffer") {
      arity(2);
      if (!object.channels) invalid("Set the channel count before preparing audio");
      const int frames=integer(args[2],1,managed_dsp_values/object.channels);
      byte_buffer(task,args[3],static_cast<size_t>(frames)*object.channels*sizeof(double));
      auto token=args[3].at("handle").get<std::string>();
      Json result{{"frames",frames},{"buffer",args[3]}};
      auto* buffer=dsp->GetBuffer(frames);
      if (!buffer) throw Error("NATIVE_RESOURCE","Pitch shifter refused the input buffer");
      object.prepared=buffer;
      object.prepared_frames=frames;
      object.pitch_input_buffer=std::move(token);
      return result;
    }
    else if (method=="BufferDone") {
      arity(1);
      if (!object.channels) invalid("Set the channel count before submitting audio");
      if (object.prepared_frames>=0) {
        const int frames=integer(args[2],0,object.prepared_frames);
        const auto samples=dsp_input({{"buffer",{{"handle",object.pitch_input_buffer}}},
          {"samples",frames*object.channels}},object.channels,managed_dsp_values);
        std::copy(samples.begin(),samples.end(),object.prepared);
        dsp->BufferDone(frames);
        clear_prepared();
        return nullptr;
      }
      auto samples=dsp_input(args[2],object.channels,managed_dsp_values);
      int frames=static_cast<int>(samples.size())/object.channels;
      if (!frames) return nullptr;
      auto buffer=dsp->GetBuffer(frames);
      if (!buffer) throw Error("NATIVE_RESOURCE","Pitch shifter refused the input buffer");
      std::copy(samples.begin(),samples.end(),buffer);
      dsp->BufferDone(frames);
    } else if (method=="GetSamples") {
      const bool managed=args.size()==4;
      arity(managed?2:1);
      if (!object.channels) invalid("Set the channel count before reading audio");
      int frames=integer(args[2],1,(managed?managed_dsp_values:dsp_values)/object.channels);
      const auto destination=managed ? byte_buffer(task,args[3],frames*object.channels*sizeof(double)) : nullptr;
      std::vector<double> samples(frames*object.channels);
      using Clock=std::chrono::steady_clock;
      task.check();
      const auto started=Clock::now();
      int read=dsp->GetSamples(frames,samples.data());
      if (managed && task.deadline!=Clock::time_point::max()) {
        const auto allowance=std::min(task.dsp_read_allowance,Clock::now()-started);
        task.dsp_read_allowance-=allowance;
        task.deadline+=allowance;
      }
      if (read<0 || read>frames) throw Error("NATIVE_RESULT","Invalid pitch-shifter output extent");
      task.check();
      return dsp_output(samples,read,object.channels,destination,managed ? args[3] : Json{});
    } else invalid("Unknown pitch-shifter method");
  } else if (object.type=="REAPER_Resample_Interface*") {
    auto dsp=static_cast<REAPER_Resample_Interface*>(handle);
    if (object.prepared_frames>=0 && method!="ResampleOut" && method!="Reset")
      invalid("Finish the pending resampler block first");
    if (method=="Extended") {
      if (args.size()<3) invalid("Expected a resampler operation");
      const int operation=integer(args[2],0,INT32_MAX);
      switch (operation) {
      case RESAMPLE_EXT_SETRSMODE: {
        arity(2);
        const int mode=integer(args[3],-1,INT32_MAX);
        if (mode>=0) {
          const auto enumerate=reinterpret_cast<decltype(sdk_Resample_EnumModes)>(task.host.native_function("Resample_EnumModes"));
          if (!enumerate || !enumerate(mode)) invalid("Unknown host resampler mode");
        }
        return dsp->Extended(operation,opaque_integer(mode),nullptr,nullptr);
      }
      case RESAMPLE_EXT_SETFEEDMODE: {
        arity(2);
        if (!args[3].is_boolean()) invalid("Expected a resampler feed-mode flag");
        const bool feed_input=args[3].get<bool>();
        const int result=dsp->Extended(operation,opaque_integer(feed_input),nullptr,nullptr);
        if (result) object.resample_feed_input=feed_input;
        return result;
      }
      case RESAMPLE_EXT_PREALLOC: {
        arity(4);
        const int channels=integer(args[3],1,64);
        const int input=integer(args[4],1,65536/channels), output=integer(args[5],1,65536/channels);
        return dsp->Extended(operation,opaque_integer(channels),opaque_integer(input),opaque_integer(output));
      }
      case RESAMPLE_EXT_RESETWITHFRACPOS: {
        arity(2);
        double position=finite(args[3]);
        if (position<0 || position>=1) invalid("Expected a fractional sample position in [0,1)");
        return dsp->Extended(operation,&position,nullptr,nullptr);
      }
      default: invalid("Unsupported typed resampler operation");
      }
    } else if (method=="SetRates") {
      arity(2);
      double in=positive(2),out=positive(3);
      if (in<1 || out<1 || in>768000 || out>768000) invalid("Invalid resampler rates");
      dsp->SetRates(in,out); object.resample_ratio=in/out;
    }
    else if (method=="Reset") { arity(0); dsp->Reset(); object.prepared=nullptr; object.prepared_frames=-1; }
    else if (method=="GetCurrentLatency") { arity(0); return encode(dsp->GetCurrentLatency()); }
    else if (method=="ResamplePrepare") {
      const bool managed=args.size()==5;
      arity(managed?3:2);
      if (managed && args[4]!=true) invalid("Expected true to prepare a managed resampler block");
      const int limit=managed?managed_dsp_values:dsp_values;
      int channels=integer(args[3],1,64), frames=integer(args[2],1,limit/channels);
      if (!object.resample_feed_input && frames*object.resample_ratio*channels>limit)
        invalid("Required input exceeds the audio block limit");
      ReaSample* buffer=nullptr;
      int count=dsp->ResamplePrepare(frames,channels,&buffer);
      if (count<0 || count>limit/channels || (count && !buffer)) {
        dsp->Reset();
        throw Error("NATIVE_RESULT","Invalid resampler input extent");
      }
      object.channels=channels; object.prepared=buffer; object.prepared_frames=count;
      object.requested_frames=object.resample_feed_input ? limit/channels : frames;
      object.resample_managed=managed;
      return count;
    } else if (method=="ResampleOut") {
      const bool managed=args.size()==5;
      arity(managed?3:2);
      if (object.prepared_frames<0) invalid("Prepare a resampler block first");
      const int maximum=managed ? object.requested_frames : std::min(object.requested_frames,dsp_values/object.channels);
      const int requested=integer(args[3],1,maximum);
      const auto destination=managed ? byte_buffer(task,args[4],requested*object.channels*sizeof(double)) : nullptr;
      auto samples=dsp_input(args[2],object.channels,object.resample_managed?managed_dsp_values:dsp_values);
      int available=static_cast<int>(samples.size())/object.channels;
      if (available>object.prepared_frames) invalid("Input exceeds the prepared block");
      std::vector<double> output(requested*object.channels);
      if (available) std::copy(samples.begin(),samples.end(),object.prepared);
      int used=dsp->ResampleOut(output.data(),available,requested,object.channels);
      object.prepared=nullptr; object.prepared_frames=-1;
      if (used<0 || used>requested) throw Error("NATIVE_RESULT","Invalid resampler output extent");
      task.check();
      return dsp_output(output,used,object.channels,destination,managed ? args[4] : Json{});
    } else invalid("Unknown resampler method");
  } else if (object.type=="MIDI_eventlist*" || object.type=="midi_Input*") {
    MIDI_eventlist* list=nullptr;
    if (object.type=="midi_Input*") {
      auto device=static_cast<midi_Input*>(handle);
      if (method=="start") { arity(0); device->start(); return nullptr; }
      if (method=="stop") { arity(0); device->stop(); return nullptr; }
      if (method=="RunPreNoteTracking") { arity(1); device->RunPreNoteTracking(integer(args[2],0,1)); return nullptr; }
      if (method=="SwapBufs") { arity(1); device->SwapBufs(uint32(args[2])); return nullptr; }
      if (method=="SwapBufsPrecise") { arity(2); device->SwapBufsPrecise(uint32(args[2]),finite(args[3])); return nullptr; }
      if (method!="GetReadBuf") invalid("Unknown MIDI input method");
      if (args.size()!=2 && args.size()!=4) invalid("Expected a MIDI cursor and event count");
      list=device->GetReadBuf();
      if (!list) return nullptr;
    } else {
      list=static_cast<MIDI_eventlist*>(handle);
      if (method=="GetSize") { arity(0); return list->GetSize(); }
      if (method=="Empty") { arity(0); list->Empty(); return nullptr; }
      if (method=="AddItem") {
        arity(1);
        Slot slot; auto event=midi_event(args[2],slot);
        if (list->GetSize()>262144-event->size-16) invalid("MIDI event list exceeds the document limit");
        list->AddItem(event); return nullptr;
      }
      if (method!="EnumItems" && method!="DeleteItem" && method!="ReadRange") invalid("Unknown MIDI event list method");
      arity(method=="ReadRange" ? 2 : 1);
    }
    const bool all=method=="GetReadBuf";
    const bool paged=method=="ReadRange" || (all && args.size()==4);
    const int target=all && !paged ? 0 : integer(args[2],0,INT32_MAX);
    const size_t event_limit=paged ? integer(args[3],1,256) : 0;
    Json events=Json::array();
    const int size=list->GetSize();
    bool found=false;
    size_t bytes_read=0;
    int pos=0;
    while (pos<size) {
      int start=pos;
      auto event=list->EnumItems(&pos);
      if (!event || pos<=start || pos>size) throw Error("NATIVE_RESULT","Invalid MIDI event cursor");
      if (!found && start!=target) continue;
      found=true;
      if (method=="DeleteItem") { list->DeleteItem(start); return nullptr; }
      if (event->size<0 || event->size>65536 || event->size>pos-start-static_cast<int>(offsetof(MIDI_event_t,midi_message)))
        throw Error("NATIVE_RESULT","Invalid MIDI event size");
      if (paged && bytes_read+event->size>49152) {
        if (events.empty()) throw Error("NATIVE_DATA_LIMIT","One MIDI event exceeds the page budget");
        return Json{{"events",std::move(events)},{"next",start},{"done",false}};
      }
      const auto bytes=reinterpret_cast<const unsigned char*>(event)+offsetof(MIDI_event_t,midi_message);
      Json data={{"frameOffset",event->frame_offset},{"bytes",std::vector<unsigned char>(bytes,bytes+event->size)}};
      if (!all && !paged) return Json{{"event",std::move(data)},{"next",pos}};
      if (!paged && pos>65536) throw Error("NATIVE_DATA_LIMIT","MIDI input block exceeds the result budget");
      events.push_back(std::move(data));
      if (paged && events.size()==event_limit) return Json{{"events",std::move(events)},{"next",pos},{"done",pos==size}};
      bytes_read+=event->size;
    }
    if (paged) {
      if (!found && target!=size) invalid("Expected an SDK MIDI event boundary");
      return Json{{"events",std::move(events)},{"next",size},{"done",true}};
    }
    if (!all && target!=size) invalid("Expected an SDK MIDI event boundary");
    return all ? std::move(events) : Json(nullptr);
  } else if (object.type=="midi_Output*") {
    if ((task.access & (native_midi_messages|128|2))!=(native_midi_messages|128|2))
      throw Error("PERMISSION_DENIED","Direct MIDI output requires full hardware message access");
    auto device=static_cast<midi_Output*>(handle);
    if (method=="SetStreamDelay") {
      arity(1);
      const auto owner=std::get_deleter<OwnedResource>(resource->second);
      if (!owner || !owner->midi_stream_delay) invalid("Expected streaming output opened with a timing value");
      const int delay=integer(args[2],INT32_MIN,INT32_MAX);
#ifdef _WIN32
      static_assert(sizeof(LONG)==sizeof(int) && alignof(int)>=alignof(LONG));
      return InterlockedExchange(reinterpret_cast<volatile LONG*>(owner->midi_stream_delay),delay);
#else
      return __atomic_exchange_n(owner->midi_stream_delay,delay,__ATOMIC_SEQ_CST);
#endif
    }
    if (method=="BeginBlock") { arity(0); device->BeginBlock(); }
    else if (method=="EndBlock") { arity(3); device->EndBlock(integer(args[2],0,INT32_MAX),positive(3),positive(4)); }
    else if (method=="Send") {
      arity(4);
      device->Send(integer(args[2],128,255),integer(args[3],0,255),integer(args[4],0,255),integer(args[5],-1,INT32_MAX));
    } else if (method=="SendMsg") {
      arity(2); Slot slot; auto event=midi_event(args[2],slot);
      device->SendMsg(event,integer(args[3],-1,INT32_MAX));
    } else invalid("Unknown MIDI output method");
  } else if (object.type=="REAPER_PeakGet_Interface*" || object.type=="REAPER_PeakBuild_Interface*") {
    auto reader=object.type=="REAPER_PeakGet_Interface*" ? static_cast<REAPER_PeakGet_Interface*>(handle) : nullptr;
    auto builder=reader ? nullptr : static_cast<REAPER_PeakBuild_Interface*>(handle);
    if (method=="GetMaxPeakRes" && reader) { arity(0); return encode(reader->GetMaxPeakRes()); }
    const auto owner=std::get_deleter<OwnedResource>(resource->second);
    const int manual_channels=owner ? owner->manual_peak_channels : 0;
    if (method=="Run" && builder) {
      arity(0);
      if (manual_channels) invalid("Run requires a builder with a PCM source");
      return builder->Run();
    }
    if (method=="ProcessSamples" && builder) {
      arity(5);
      if (!(task.access & 2)) throw Error("PERMISSION_DENIED","Peak mutation requires write access");
      if (!manual_channels) invalid("ProcessSamples requires a builder created without a PCM source");
      write_planes(integer(args[4],manual_channels,manual_channels),[&](auto... samples){ builder->ProcessSamples(samples...); });
      return nullptr;
    }
    if (method=="GetLastSecondPeaks" && builder) {
      arity(1); std::vector<double> data(integer(args[2],1,65536));
      int count=builder->GetLastSecondPeaks(static_cast<int>(data.size()),data.data());
      if (count<0 || count>static_cast<int>(data.size())) throw Error("NATIVE_RESULT","Invalid peak extent");
      data.resize(count); return data;
    }
    if (method!="GetPeakInfo") invalid("Unknown peak interface method");
    return reader ? read_peaks(reader) : read_peaks(builder);
  } else if (object.type=="PCM_sink*") {
    auto sink=static_cast<PCM_sink*>(handle);
    auto* owner=std::get_deleter<OwnedResource>(resource->second);
    auto require_sink_write=[&] {
      if (!(task.access & 2)) throw Error("PERMISSION_DENIED","Sink mutation requires write access");
      if (owner->sink_finished) throw Error("NATIVE_STATE","PCM sink has finished writing");
    };
    if (method=="Extended") {
      if (args.size()<3) invalid("Expected a PCM sink operation");
      const int operation=integer(args[2],0,INT32_MAX);
      switch (operation) {
      case PCM_SINK_EXT_DONE: {
        if (args.size()>5) invalid("Expected an optional parent window and metadata entries");
        require_sink_write();
        if (!(task.access & 16)) throw Error("PERMISSION_DENIED","Sink completion requires host UI access");
        if (resource->second.use_count()!=1) throw Error("RESOURCE_BUSY","Release derived PCM sources before finishing the sink");
        HWND parent=nullptr;
        if (args.size()>3 && !args[3].is_null()) {
          parent=static_cast<HWND>(args[3]=="self" ? (task.own_window ? task.own_window() : nullptr)
                                                   : task.resolve(args[3],"HWND"));
          if (!parent) throw Error("WINDOW_UNAVAILABLE","No live parent window for sink completion");
        }
        struct Metadata {
          std::vector<std::string> text;
          std::vector<char*> pointers;
        };
        char** entries=nullptr;
        if (args.size()>4 && !args[4].is_null()) {
          const auto& data=args[4];
          if (!data.is_array() || data.size()>128) invalid("Expected up to 128 metadata key/value pairs");
          auto metadata=std::make_shared<Metadata>();
          metadata->text.reserve(2*data.size());
          size_t bytes=0;
          for (const auto& entry:data) {
            if (!entry.is_array() || entry.size()!=2) invalid("Expected a metadata key/value pair");
            const auto& key=string_arg(entry[0]);
            const auto& value=string_arg(entry[1]);
            bytes+=key.size()+value.size()+2;
            if (key.empty() || bytes>native_buffer_capacity) invalid("Invalid metadata key or extent");
            metadata->text.push_back(key);
            metadata->text.push_back(value);
          }
          metadata->pointers.reserve(metadata->text.size()+1);
          for (auto& text:metadata->text) metadata->pointers.push_back(text.data());
          metadata->pointers.push_back(nullptr);
          entries=metadata->pointers.data();
          owner->sink_final_metadata=std::move(metadata);
        }
        const auto lifetime=resource->second;
        owner->sink_finished=true;
        return task.interact([&]{return sink->Extended(operation,parent,entries,nullptr);});
      }
      case PCM_SINK_EXT_SETQUANT: {
        arity(2);
        require_sink_write();
        if (args[3].is_null()) return sink->Extended(operation,nullptr,nullptr,nullptr);
        const auto& data=args[3];
        if (!data.is_object() || !data.contains("doquant") || !data["doquant"].is_boolean())
          invalid("Expected a MIDI quantization descriptor or null");
        auto quant=std::make_shared<midi_quantize_mode_t>(midi_quantization(data,data["doquant"].get<bool>()));
        if (owner->sink_arguments.size()>=1024) throw Error("HANDLE_LIMIT","Sink parameter limit reached");
        owner->sink_arguments.push_back(quant);
        return sink->Extended(operation,quant.get(),nullptr,nullptr);
      }
      case PCM_SINK_EXT_GIVE_TRACK_HINT: {
        if (args.size()<4 || args.size()>5) invalid("Expected a track and optional PCM source");
        require_sink_write();
        if (!owner->sink_track_hint)
          throw Error("NATIVE_UNAVAILABLE","This PCM sink has no verified synchronous track hint contract");
        const bool accepts_source=owner->sink_track_hint==REAWEB_SINK_TRACK_HINT_SYNC_SOURCE_V1;
        if (args.size()==5 && !accepts_source) invalid("This PCM sink only accepts a track hint");
        const auto track=task.resolve(args[3],"MediaTrack*");
        const auto valid=reinterpret_cast<decltype(sdk_ValidatePtr2)>(task.host.native_function("ValidatePtr2"));
        if (!valid || !valid(static_cast<ReaProject*>(task.project),track,"MediaTrack*"))
          throw Error("INVALID_HANDLE","Track hint requires a live track in the current project");
        void* source=nullptr;
        if (args.size()==5 && !args[4].is_null()) {
          source=task.resolve(args[4],"PCM_source*");
          const auto& key=args[4]["handle"].get_ref<const std::string&>();
          if (!task.handles.resources.count(key) && !valid(static_cast<ReaProject*>(task.project),source,"PCM_source*"))
            throw Error("INVALID_HANDLE","Borrowed source must belong to the current project");
        }
        task.check();
        return sink->Extended(operation,track,nullptr,source);
      }
      case PCM_SINK_EXT_CREATESOURCE: {
        arity(1);
        if (task.handles.resources.size()>=16 || task.handles.objects.size()>=4096)
          throw Error("HANDLE_LIMIT","Document resource limit reached");
        const auto destroy=reinterpret_cast<decltype(sdk_PCM_Source_Destroy)>(task.host.native_function("PCM_Source_Destroy"));
        if (!destroy) throw Error("NATIVE_UNAVAILABLE","Host cannot release the returned PCM source");
        OwnedResource source_owner{[destroy](void* ptr){destroy(static_cast<PCM_source*>(ptr));},{}};
        source_owner.parent=resource->second;
        PCM_source* source=nullptr;
        const int status=sink->Extended(operation,&source,nullptr,nullptr);
        Json source_handle=nullptr;
        if (source) {
          auto owned=std::shared_ptr<void>(source,std::move(source_owner));
          task.check();
          const auto key=external_token();
          source_handle={{"handle",key}};
          task.handles.resources.emplace(key,std::move(owned));
          try { task.handles.objects.emplace(key,NativeHandles::Object{source,"PCM_source*",key}); }
          catch (...) { task.handles.resources.erase(key); throw; }
        }
        return Json{{"returnValue",status},{"out",{{"source",source_handle}}}};
      }
      case PCM_SINK_EXT_VERIFYFMT: {
        arity(3);
        int rate=integer(args[3],1,768000), channels=integer(args[4],1,64);
        const int status=sink->Extended(operation,&rate,&channels,nullptr);
        return Json{{"returnValue",status},{"out",{{"srate",rate},{"nch",channels}}}};
      }
      case PCM_SINK_EXT_GETBITDEPTH: {
        arity(1);
        int bits=0;
        const int status=sink->Extended(operation,&bits,nullptr,nullptr);
        return Json{{"returnValue",status},{"out",{{"bitDepth",status ? Json(bits) : Json(nullptr)}}}};
      }
      case PCM_SINK_EXT_IS_DUMMY:
      case PCM_SINK_EXT_IS_VIDEO:
        arity(1);
        return sink->Extended(operation,nullptr,nullptr,nullptr);
      case PCM_SINK_EXT_SETRATE:
      case PCM_SINK_EXT_SETCURBLOCKTIME: {
        arity(2);
        require_sink_write();
        double value=operation==PCM_SINK_EXT_SETRATE ? positive(3) : finite(args[3]);
        return sink->Extended(operation,&value,nullptr,nullptr);
      }
      case PCM_SINK_EXT_ADDCUE: {
        arity(2);
        require_sink_write();
        if (owner->sink_arguments.size()>=1024) throw Error("HANDLE_LIMIT","Sink cue limit reached");
        if (args[3].is_number()) {
          auto position=std::make_shared<double>(finite(args[3]));
          owner->sink_arguments.push_back(position);
          return sink->Extended(operation,nullptr,position.get(),nullptr);
        }
        const auto& data=args[3];
        if (!data.is_object() || !data.contains("time")) invalid("Expected a cue or transient position");
        struct Cue { REAPER_cue sdk{}; std::string name; };
        auto cue=std::make_shared<Cue>();
        cue->sdk.m_time=finite(data.at("time"));
        cue->sdk.m_endtime=finite(data.value("endTime",data.at("time")));
        const auto region=data.value("isRegion",Json(false));
        if (!region.is_boolean()) invalid("Expected a region flag");
        cue->sdk.m_isregion=region.get<bool>();
        if (cue->sdk.m_isregion && cue->sdk.m_endtime<cue->sdk.m_time) invalid("Cue end precedes its start");
        cue->sdk.m_flags=integer(data.value("flags",Json(0)),INT32_MIN,INT32_MAX);
        if (const auto name=data.find("name"); name!=data.end() && !name->is_null()) {
          cue->name=string_arg(*name);
          if (cue->name.size()>4096) invalid("Cue name exceeds the sink text limit");
          cue->sdk.m_name=cue->name.data();
        }
        owner->sink_arguments.push_back(cue);
        return sink->Extended(operation,&cue->sdk,nullptr,nullptr);
      }
      default: invalid("Unsupported typed PCM sink operation");
      }
    }
    if (method=="GetOutputInfoString") {
      arity(1);
      std::vector<char> buffer(integer(args[2],1,262144),0);
      sink->GetOutputInfoString(buffer.data(),static_cast<int>(buffer.size()));
      return utf8(buffer.data(),buffer.size());
    }
    if (method=="GetLastSecondPeaks") {
      arity(1);
      std::vector<double> samples(integer(args[2],1,8192));
      const int read=sink->GetLastSecondPeaks(static_cast<int>(samples.size()),samples.data());
      if (read<0 || read>static_cast<int>(samples.size())) throw Error("NATIVE_RESULT","Invalid sink peak extent");
      samples.resize(read);
      return samples;
    }
    if (method=="GetPeakInfo") return read_peaks(sink);
    if (method=="GetFileName") { arity(0); return utf8(sink->GetFileName()); }
    if (method=="GetFileSize") { arity(0); return Json{{"int64",std::to_string(sink->GetFileSize())}}; }
    if (method=="GetNumChannels") { arity(0); return sink->GetNumChannels(); }
    if (method=="GetLength") { arity(0); return encode(sink->GetLength()); }
    if (method=="GetStartTime") { arity(0); return encode(sink->GetStartTime()); }
    if (method=="WantMIDI") { arity(0); return sink->WantMIDI(); }
    require_sink_write();
    if (method=="SetStartTime") { arity(1); sink->SetStartTime(finite(args[2])); }
    else if (method=="WriteMIDI") {
      arity(3);
      auto events=static_cast<MIDI_eventlist*>(task.resolve(args[2],"MIDI_eventlist*"));
      sink->WriteMIDI(events,integer(args[3],0,INT32_MAX),positive(4));
    } else if (method=="WriteDoubles") {
      arity(5);
      const int sink_channels=sink->GetNumChannels();
      const int max_channels=std::clamp(sink_channels,128,512);
      const int channels=integer(args[4],1,max_channels);
      if (owner->sink_mp3_downmix && channels!=sink_channels)
        invalid("Use the channel count reported by the MP3 encoder");
      if (owner->sink_low_input_rate>0 && owner->sink_low_input_rate<200) {
        const int resampled=65536*owner->sink_low_input_rate/(200*channels);
        // Vorbis preserves the input rate. Only extend the block for the encoder's actual channel layout.
        const bool vorbis=owner->sink_extended_vorbis && channels<=vorbis_channel_limit;
        const int limit=vorbis ? std::max(channels==sink_channels ? 256 : 16,resampled) : resampled;
        if (integer(args[3],1,65536/channels)>limit)
          invalid("Low-rate encoder write exceeds the resampling budget");
      }
      write_planes(channels,[&](auto... samples) {
        task.check();
        const auto write=[&]{ sink->WriteDoubles(samples...); };
        if (owner->sink_low_input_rate || owner->sink_extended_vorbis) task.interact(write);
        else write();
      });
    } else invalid("Unknown PCM sink method");
  } else invalid("Unsupported SDK interface method");
  return nullptr;
}

struct Entry {
  const char* name;
  const char* metadata;
  Json (*invoke)(NativeTask&, const Json&, const Json&, void*);
};
const Entry entries[] = {
#include "native_registry.inc"
};
constexpr const char* script_helpers[] = {"method", "read", "release"};
const Entry* lookup(const std::string& name) {
  static const auto index = [] {
    std::map<std::string, const Entry*> m;
    for (auto& e : entries) m.emplace(e.name, &e);
    return m;
  }();
  auto it = index.find(name);
  return it == index.end() ? nullptr : it->second;
}
const Json& metadata(const Entry& e) {
  static std::map<const Entry*, Json> cache;
  auto it = cache.find(&e);
  if (it == cache.end()) it = cache.emplace(&e, Json::parse(e.metadata)).first;
  return it->second;
}
std::string identity(NativeTask& t, void* addr, const std::string& type) {
  if (type == "ReaProject*") {
    auto validate=reinterpret_cast<decltype(sdk_ValidatePtr2)>(t.host.native_function("ValidatePtr2"));
    auto master=reinterpret_cast<decltype(sdk_GetMasterTrack)>(t.host.native_function("GetMasterTrack"));
    if (!validate || !master || !t.host.track_guid || !validate(nullptr,addr,"ReaProject*")) return {};
    auto track=master(static_cast<ReaProject*>(addr));
    if (!track) return {};
    auto guid=t.host.track_guid(track);
    return std::string(reinterpret_cast<const char*>(guid.data()),guid.size());
  }
  auto valid = reinterpret_cast<decltype(sdk_ValidatePtr2)>(t.host.native_function("ValidatePtr2"));
  if (type == "ProjectMarker*") {
    auto f = reinterpret_cast<decltype(sdk_GetSetRegionOrMarkerInfo_String)>(t.host.native_function("GetSetRegionOrMarkerInfo_String"));
    char id[64]{};
    return f && f(static_cast<ReaProject*>(t.project), static_cast<ProjectMarker*>(addr), "GUID", id, false) ? id : "";
  }
  if (!valid || !valid(static_cast<ReaProject*>(t.project), addr, type.c_str())) return {};
  if (type == "MediaTrack*") {
    if (!t.host.track_guid) return {};
    auto guid = t.host.track_guid(addr);
    if (guid == Guid{}) return {};
    return std::string(reinterpret_cast<const char*>(guid.data()), guid.size());
  }
  char guid[64]{};
  bool ok = false;
  if (type == "MediaItem*") {
    auto f = reinterpret_cast<decltype(sdk_GetSetMediaItemInfo_String)>(t.host.native_function("GetSetMediaItemInfo_String"));
    ok = f && f(static_cast<MediaItem*>(addr), "GUID", guid, false);
  } else if (type == "MediaItem_Take*") {
    auto f = reinterpret_cast<decltype(sdk_GetSetMediaItemTakeInfo_String)>(t.host.native_function("GetSetMediaItemTakeInfo_String"));
    ok = f && f(static_cast<MediaItem_Take*>(addr), "GUID", guid, false);
  }
  else if (type == "TrackEnvelope*") {
    auto f = reinterpret_cast<decltype(sdk_GetSetEnvelopeInfo_String)>(t.host.native_function("GetSetEnvelopeInfo_String"));
    ok = f && f(static_cast<TrackEnvelope*>(addr), "GUID", guid, false);
  }
  return ok ? guid : "";
}
const char* unavailable(NativeTask& t, const Entry* e, bool run) {
  if (!e) return "UNKNOWN_API";
  if (!e->invoke) return "UNSUPPORTED_API";
  auto& m = metadata(*e);
  if ((t.access & m.value("extraGrant",0)) != m.value("extraGrant",0) || !(t.access & 1) || (m["write"] == true && !m.contains("writeWhen") && !(t.access & 2)) || (run && !(t.access & 4)))
    return "PERMISSION_DENIED";
  if (!t.host.native_function || !t.host.native_function(e->name)) return "HOST_UNAVAILABLE";
  for (auto& dep : m.at("requires")) if (!t.host.native_function(dep.get_ref<const std::string&>().c_str())) return "HOST_UNAVAILABLE";
  return nullptr;
}
}

Json native_theme_font(const void* value) {
#ifdef _WIN32
  return theme_font(reinterpret_cast<INT_PTR>(value),0);
#else
  LOGFONT font{};
  if (!copy_host_memory(value,&font,sizeof(font)))
    throw Error("NATIVE_RESULT","Host did not supply a readable SWELL font");
  return theme_font_fields(font,utf8(font.lfFaceName,sizeof(font.lfFaceName)));
#endif
}

const std::vector<const char*>& native_script_names() {
  static const auto names = [] {
    std::vector<const char*> result(std::begin(script_helpers), std::end(script_helpers));
    result.reserve(result.size() + std::size(entries));
    for (const auto& entry : entries) result.push_back(entry.name);
    return result;
  }();
  return names;
}

bool is_native_script_name(const std::string& name) {
  return lookup(name) || std::find(std::begin(script_helpers), std::end(script_helpers), name) != std::end(script_helpers);
}

void tick_native_source_auditions() {
  using Clock=std::chrono::steady_clock;
  if (pending_preview_completion.empty() && editor_auditions.empty()) return;
  static thread_local Clock::time_point next;
  const auto now=Clock::now();
  if (now<next) return;
  next=now+std::chrono::milliseconds(50);
  for (auto it=editor_auditions.begin();it!=editor_auditions.end();) {
    if (IsWindow(it->first)) ++it;
    else it=editor_auditions.erase(it);
  }
  for (std::size_t count=std::min<std::size_t>(pending_preview_completion.size(),8);count;--count) {
    auto entry=pending_preview_completion.begin();
    auto owner=entry->lock();
    auto* contract=owner ? std::get_deleter<OwnedResource>(owner) : nullptr;
    if (contract && !contract->transferred) {
      contract->poll_preview_completion(*static_cast<PCM_source*>(owner.get()));
      if (contract->preview_events) {
        pending_preview_completion.splice(pending_preview_completion.end(),pending_preview_completion,entry);
        continue;
      }
    }
    if (contract) contract->preview_scheduled=false;
    pending_preview_completion.erase(entry);
  }
}

void NativeTask::check() const {
  if (cancelled()) throw Error("NATIVE_CANCELLED", "Native task was cancelled");
  if (std::chrono::steady_clock::now() >= deadline) throw Error("NATIVE_TIMEOUT", "Native task exceeded its deadline");
}
void set_native_font_dependency(NativeTask& task,const Json& font,std::shared_ptr<void> dependency) {
  const auto owned=task.handles.resources.find(font.at("handle").get_ref<const std::string&>());
  if (owned==task.handles.resources.end())
    throw Error("INVALID_HANDLE","Expected a document-owned LICE font");
  std::get_deleter<OwnedResource>(owned->second)->parent=std::move(dependency);
}
int declare_sink_track_hint(void* sink,int contract) {
  if (!active_sink_factory || !sink ||
      (contract!=REAWEB_SINK_TRACK_HINT_SYNC_V1 && contract!=REAWEB_SINK_TRACK_HINT_SYNC_SOURCE_V1)) return 0;
  auto& declaration=*active_sink_factory;
  if (declaration.sink && (declaration.sink!=sink || declaration.contract!=contract)) {
    declaration.contract=0;
    return 0;
  }
  declaration={sink,contract};
  return 1;
}
int declare_source_item_context(void* source,int contract) {
  if (!active_source_factory || !source || contract!=REAWEB_SOURCE_ITEM_CONTEXT_SYNC_V1) return 0;
  return active_source_factory->item_context.record(source);
}
int declare_source_slices(void* source,int contract) {
  if (!active_source_factory || !source || contract!=REAWEB_SOURCE_SLICES_OWNED_V1) return 0;
  return active_source_factory->slices.record(source);
}
int declare_source_midi_preview(void* source,int contract) {
  if (!active_source_factory || !source || (contract!=REAWEB_SOURCE_MIDI_PREVIEW_COPY_V1 &&
      contract!=REAWEB_SOURCE_MIDI_PREVIEW_RETAIN_V1 && contract!=REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1)) return 0;
  return active_source_factory->midi_preview.record(source,contract);
}
bool NativeTask::validate_encoder_config(const std::vector<char>& data,bool published,bool extension_query) const {
  uint32_t tag;
  if (data.size()<sizeof(tag)) invalid("Expected an SDK encoder format tag or configuration");
  const auto& configs=handles.encoder_configs;
  if (!published && data.size()!=sizeof(tag) && std::find(configs.begin(),configs.end(),data)==configs.end())
    invalid("Expected a configuration returned by the host encoder dialog");
  std::memcpy(&tag,data.data(),sizeof(tag));
  const auto enumerate=reinterpret_cast<decltype(sdk_PCM_Sink_Enum)>(host.native_function("PCM_Sink_Enum"));
  for (int idx=0;idx<1024;++idx) {
    const char* description=nullptr;
    const auto installed=enumerate(idx,&description);
    if (!installed) break;
    if (tag==installed) return true;
  }
  if (extension_query && data.size()==sizeof(tag)) return false;
  invalid("Unknown encoder format ID");
}
Json NativeTask::handle(void* addr, const std::string& type) {
  if (!addr) return nullptr;
  auto guid = identity(*this, addr, type);
  if (guid.empty()) throw Error("INVALID_HANDLE", "Host object is unavailable");
  auto key = std::make_tuple(addr,type,std::string());
  auto it = handles.tokens.find(key);
  if (it != handles.tokens.end() && handles.objects.at(it->second).identity == guid)
    return {{"handle", it->second}};
  if (it != handles.tokens.end()) handles.objects.erase(it->second);
  if (handles.objects.size() >= 4096) throw Error("HANDLE_LIMIT", "Document handle table is full");
  auto token = external_token();
  handles.tokens[key] = token;
  handles.objects[token] = {addr, type, std::move(guid)};
  if (type!="ReaProject*" && host.current_project && project!=host.current_project())
    handles.objects.at(token).project_token=handle(project,"ReaProject*").at("handle").get<std::string>();
  return {{"handle", token}};
}
void* NativeTask::resolve(const Json& v, const std::string& type) {
  if (!v.is_object() || v.size() != 1 || !v.contains("handle") || !v["handle"].is_string())
    throw Error("INVALID_HANDLE", "Expected a document-owned handle");
  if (type=="LICE_IBitmap*" && api!="LICE__Destroy") {
    auto reg=handles.registrations.find(v["handle"].get_ref<const std::string&>());
    if (reg!=handles.registrations.end() && reg->second->drawing_surface) return reg->second->drawing_surface();
  }
  auto it = handles.objects.find(v["handle"].get_ref<const std::string&>());
  if (it == handles.objects.end() || it->second.type != type)
    throw Error("INVALID_HANDLE", "Object handle is invalid or stale");
  if (handles.resources.count(it->first)) {
    if (type=="LICE_IBitmap*" && it->second.system_bitmap) {
      const auto bitmap=static_cast<LICE_IBitmap*>(it->second.address);
      const bool shape_query=api=="LICE__GetWidth" || api=="LICE__GetHeight" || api=="LICE__GetRowSpan" ||
        api=="LICE__IsFlipped" || api=="LICE__resize" || api=="LICE__Destroy";
      if (!shape_query && bitmap->getBits() && (bitmap->getWidth()<0 || bitmap->getHeight()<0))
        invalid("Restore positive bitmap dimensions before accessing retained pixels");
      const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
      const bool supports_scaling=api=="LICE_Arc" || api=="LICE_RoundRect" || api=="LICE_DrawChar" ||
        api=="LICE_DrawText" || api=="LICE_GradRect";
      if (!shape_query && scale>0 && !supports_scaling && api!="LICE_DrawGlyph" &&
          api!="LICE_Blit" && api!="LICE_RotatedBlit" &&
          api!="LICE__GetBits" && api!="LICE_Clear" && api!="LICE_ScaledBlit" &&
          api!="LICE_ThickFLine" && api!="LICE_FillRect" && api!="LICE_FillConvexPolygon" &&
          api!="WDL_VirtualWnd_ScaledBlitBG" && api!="LICE_PutPixel" &&
          api!="LICE_DrawRect" && api!="LICE_BorderedRect" && api!="LICE_Line" && api!="LICE_LineInt" &&
          api!="LICE_Circle" && api!="LICE_FillCircle" && api!="LICE_DrawCBezier" &&
          api!="LICE_FillCBezier" && api!="LICE_FillTriangle" && api!="LICE_FillTrapezoid" &&
          api!="LICE__DrawText")
        invalid("This bitmap operation requires unscaled storage");
    }
    return it->second.address;
  }
  if (type=="ReaProject*" && it->second.identity=="source-project") {
    const auto& source_token=it->second.parent;
    const auto borrowed=handles.objects.find(source_token);
    PCM_source* source=nullptr;
    if (borrowed!=handles.objects.end() && borrowed->second.type=="PCM_source*" &&
        !handles.resources.count(source_token)) {
      const auto owner=handles.objects.find(borrowed->second.parent);
      if (owner!=handles.objects.end() && owner->second.type=="MediaItem_Take*") {
        const auto take=static_cast<MediaItem_Take*>(resolve(Json{{"handle",owner->first}},"MediaItem_Take*"));
        const auto get_source=reinterpret_cast<decltype(sdk_GetMediaItemTake_Source)>(
          host.native_function("GetMediaItemTake_Source"));
        source=get_source ? get_source(take) : nullptr;
        if (!source || source!=borrowed->second.address)
          throw Error("INVALID_HANDLE","Subproject take source changed");
      }
    }
    if (!source) source=static_cast<PCM_source*>(resolve(Json{{"handle",source_token}},"PCM_source*"));
    auto get=reinterpret_cast<decltype(sdk_GetSubProjectFromSource)>(host.native_function("GetSubProjectFromSource"));
    if (!get || get(source)!=it->second.address) throw Error("INVALID_HANDLE","Subproject source changed");
    return it->second.address;
  }
  if (type == "HWND") {
    auto& obj = it->second;
    if (obj.window_alive) {
      if (!obj.window_alive()) throw Error("INVALID_HANDLE","Window has closed");
      return obj.address;
    }
    if (!obj.fx_guid.empty()) {
      auto current = fx_window(*this,obj.identity,Json{{"handle",obj.parent}},obj.fx_index);
      if (current.first != obj.address || current.second != obj.fx_guid) throw Error("INVALID_HANDLE","Floating FX window changed");
      return current.first;
    }
    auto get = reinterpret_cast<decltype(sdk_GetMainHwnd)>(host.native_function(obj.identity.c_str()));
    HWND live = get ? get() : nullptr;
    if (!live || live != obj.address) throw Error("INVALID_HANDLE", "Window role changed");
    if (obj.identity == "MIDIEditor_GetActive") {
      auto take = resolve(Json{{"handle", obj.parent}}, "MediaItem_Take*");
      auto f = reinterpret_cast<decltype(sdk_MIDIEditor_GetTake)>(host.native_function("MIDIEditor_GetTake"));
      if (!f || f(live) != take) throw Error("INVALID_HANDLE", "Active MIDI editor take changed");
    }
    return live;
  }
  if (type == "PCM_source*") {
    auto& obj = it->second;
    struct RestoreSourceProject {
      void*& current;
      void* previous;
      ~RestoreSourceProject() { current=previous; }
    } restore{project,project};
    if (api=="ValidatePtr2" && obj.depth && host.current_project) {
      // The SDK query project need not own the take that backs this borrowed source.
      auto owner=handles.objects.find(obj.parent);
      for (unsigned n=1;n<obj.depth && owner!=handles.objects.end() && owner->second.type=="PCM_source*";++n)
        owner=handles.objects.find(owner->second.parent);
      if (owner!=handles.objects.end() && owner->second.type=="MediaItem_Take*") {
        const auto& token=owner->second.project_token;
        project=token.empty() ? host.current_project() : resolve(Json{{"handle",token}},"ReaProject*");
      }
    }
    if (project_revision(*this) != obj.revision) throw Error("INVALID_HANDLE", "Borrowed source project revision changed");
    if (obj.parent=="metronome") {
      auto offset=reinterpret_cast<decltype(sdk_projectconfig_var_getoffs)>(host.native_function("projectconfig_var_getoffs"));
      auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function("projectconfig_var_addr"));
      int size=0, idx=offset("__metronome_ptr",&size);
      auto src=idx>=0 && size==sizeof(PCM_source*) ? static_cast<PCM_source**>(get(static_cast<ReaProject*>(project),idx)) : nullptr;
      if (!src || *src!=obj.address) throw Error("INVALID_HANDLE","Metronome source changed");
      return *src;
    }
    if (obj.parent == "edit-source") {
      auto get=reinterpret_cast<decltype(sdk_GetItemEditingTime2)>(host.native_function("GetItemEditingTime2"));
      auto valid=reinterpret_cast<decltype(sdk_ValidatePtr2)>(host.native_function("ValidatePtr2"));
      PCM_source* current=nullptr; int flags=0;
      get(&current,&flags);
      if (current!=obj.address || !valid(static_cast<ReaProject*>(project),current,"PCM_source*"))
        throw Error("INVALID_HANDLE","Live edit source changed");
      return current;
    }
    auto parent = handles.objects.find(obj.parent);
    if (parent == handles.objects.end()) throw Error("INVALID_HANDLE", "Source owner expired");
    auto owner = resolve(Json{{"handle", obj.parent}}, parent->second.type);
    PCM_source* live;
    if (parent->second.type == "MediaItem_Take*") {
      auto f = reinterpret_cast<decltype(sdk_GetMediaItemTake_Source)>(host.native_function("GetMediaItemTake_Source"));
      live = f(static_cast<MediaItem_Take*>(owner));
    } else {
      auto f = reinterpret_cast<decltype(sdk_GetMediaSourceParent)>(host.native_function("GetMediaSourceParent"));
      live = f(static_cast<PCM_source*>(owner));
    }
    if (live != obj.address) throw Error("INVALID_HANDLE", "Source has been replaced");
    return live;
  }
  if (type == "HMENU") {
    auto get=reinterpret_cast<decltype(sdk_GetContextMenu)>(host.native_function("GetContextMenu"));
    if (!get || get(std::stoi(it->second.parent))!=it->second.address) throw Error("INVALID_HANDLE","Menu role changed");
    return it->second.address;
  }
  if (type == "KbdSectionInfo*") {
    auto f = reinterpret_cast<decltype(sdk_SectionFromUniqueID)>(host.native_function("SectionFromUniqueID"));
    if (f(std::stoi(it->second.parent)) != it->second.address) throw Error("INVALID_HANDLE", "Action section changed");
    return it->second.address;
  }
  if (type == "ProjectMarker*") {
    auto find = reinterpret_cast<decltype(sdk_GetRegionOrMarker)>(host.native_function("GetRegionOrMarker"));
    if (!find || find(static_cast<ReaProject*>(project), -1, it->second.identity.c_str()) != it->second.address)
      throw Error("INVALID_HANDLE", "Project marker is invalid or stale");
    return it->second.address;
  }
  if (identity(*this, it->second.address, type) != it->second.identity)
    throw Error("INVALID_HANDLE", "Object handle is invalid or stale");
  return it->second.address;
}

Json NativeTask::describe(const std::string& name, bool run) {
  auto e = lookup(name);
  Json m = e ? (e->invoke ? metadata(*e) : Json::parse(e->metadata)) : Json{{"name", name}};
  auto why = unavailable(*this, e, run);
  m["available"] = !why;
  if (e && !e->invoke) m["exclusionCode"] = m.at("reason");
  m["reason"] = why ? Json(why) : Json(nullptr);
  m["runAvailable"] = !unavailable(*this, e, true);
  return m;
}
void NativeHandles::release_midi_for_save(void* project) {
  for (auto& entry:midi_attachments) {
    auto& attachment=entry.second;
    if (!attachment || attachment->project!=project) continue;
    if (!attachment->release_for_save())
      throw Error("RESOURCE_BUSY","The project still contains a managed MIDI item that could not be released");
    attachment.reset();
  }
}

Json NativeTask::call(const std::string& name, const Json& args, bool run) {
  api = name;
  if (load_save_query_only && name!="GetCurrentProjectInLoadSave")
    throw Error("PROJECT_CHANGED", "The current project changed");
  if (project_switched) throw Error("PROJECT_CHANGED","A project change must be the last SDK operation in the task");
  if (name=="method") {
    if (check_undo_scope) check_undo_scope(name,project);
    check();
    if (!(access & 1) || (run && !(access & 4))) throw Error("PERMISSION_DENIED","Missing native grant");
    ++calls;
    auto result=resource_method(*this,args);
    check();
    return result;
  }
  if (name=="release" || name=="read") {
    if (check_undo_scope) check_undo_scope(name,project);
    check();
    if (!(access & 1) || (run && !(access & 4))) throw Error("PERMISSION_DENIED","Missing native grant");
    if (!args.is_array() || args.size()!=1 || !args[0].is_object() || args[0].size()!=1 || !args[0].contains("handle") || !args[0]["handle"].is_string()) invalid("Expected one owned handle");
    const auto token=args[0]["handle"].get<std::string>();
    auto midi=handles.midi_attachments.find(token);
    if (midi!=handles.midi_attachments.end() && handles.resources.count(token) && name=="release") {
      if (midi->second && midi->second->attached())
        throw Error("RESOURCE_BUSY","Close the MIDI source editor before releasing its source");
      handles.midi_attachments.erase(midi);
      midi=handles.midi_attachments.end();
    }
    if (midi!=handles.midi_attachments.end()) {
      ++calls;
      auto& attachment=midi->second;
      if (name=="read") return Json{{"attached",attachment && attachment->attached()}};
      if (attachment && !attachment->release())
        throw Error("RESOURCE_BUSY","REAPER has not detached or released the temporary MIDI take; retry release");
      attachment.reset();
      return nullptr;
    }
    auto registration=handles.registrations.find(token);
    if (registration!=handles.registrations.end()) {
      ++calls;
      if (name=="read") {
        if (!registration->second->read) invalid("Registration does not supply data");
        auto value=registration->second->read();
        if (registration->second->type=="encoder window" && value.is_array() && value.size()>4 && value.size()<=65536) {
          auto& configs=handles.encoder_configs;
          std::vector<char> data;
          for (const auto& byte:value) data.push_back(static_cast<char>(integer(byte,0,255)));
          if (std::find(configs.begin(),configs.end(),data)==configs.end()) {
            if (configs.size()==16) configs.erase(configs.begin());
            configs.push_back(std::move(data));
          }
        }
        return value;
      }
      handles.registrations.erase(registration);
      return nullptr;
    }
    if (name=="read") {
      const auto menu=handles.objects.find(token);
      if (menu!=handles.objects.end() && menu->second.type=="HMENU" && handles.resources.count(token)) {
        ++calls;
        return native_menu_snapshot(*this,args[0]);
      }
      throw Error("INVALID_HANDLE","Expected a readable registration or owned menu");
    }
    if (const auto build=handles.borrowed_peak_builds.find(token);build!=handles.borrowed_peak_builds.end()) {
      ++calls;
      const auto release=[&]{handles.borrowed_peak_builds.erase(build);};
      const auto* lifetime=std::get_deleter<OwnedResource>(build->second);
      if (lifetime && lifetime->peak_build_interaction) interact(release);
      else release();
      return nullptr;
    }
    const auto borrowed=handles.objects.find(token);
    if (borrowed!=handles.objects.end() && borrowed->second.window_alive) {
      handles.tokens.erase({borrowed->second.address,borrowed->second.identity,std::string()});
      handles.objects.erase(borrowed);
      ++calls;
      return nullptr;
    }
    const auto resource=handles.resources.find(token);
    if (resource==handles.resources.end()) throw Error("INVALID_HANDLE","Expected a live document-owned resource");
    for (const auto& [id,entry]:handles.registrations)
      if (entry->step_peak_scan && (entry->peak_scan_source==token || entry->peak_scan_bitmap==token))
        entry->close();
    handles.resources.erase(resource);
    handles.objects.erase(token);
    ++calls;
    return nullptr;
  }
  auto e = lookup(name);
  if (auto why = unavailable(*this, e, run)) throw Error(why, "SDK call unavailable: " + name);
  auto& m = metadata(*e);
  if (name=="LICE__GetBits" && args.is_array() && args.size()==2 && (args[1]=="view" || args[1]=="storage")) {
    if (check_undo_scope) check_undo_scope(name,project);
    if (handles.registrations.size()>=16) throw Error("HANDLE_LIMIT","Document registration limit reached");
    const auto bitmap=static_cast<LICE_IBitmap*>(resolve(args[0],"LICE_IBitmap*"));
    const auto token=args[0].at("handle").get<std::string>();
    const auto owner=handles.resources.find(token);
    if (owner==handles.resources.end()) throw Error("INVALID_HANDLE","Expected an owned bitmap");
    const auto get=reinterpret_cast<decltype(sdk_LICE__GetBits)>(host.native_function(name.c_str()));
    check();
    ++calls;
    const auto bits=get(bitmap);
    if (!bits) return nullptr;
    const auto view=bitmap_pixels(*this,bitmap,bits);
    auto registration=std::make_shared<NativeRegistration>();
    const bool storage=args[1]=="storage";
    registration->type=storage ? "bitmap storage" : "bitmap pixels";
    std::weak_ptr<void> weak=owner->second;
    const auto revision=handles.objects.at(token).revision;
    if (storage && view.stride>view.width) {
      const auto owned=std::get_deleter<OwnedResource>(owner->second);
      if (!owned) throw Error("INVALID_HANDLE","Physical storage requires an SDK-owned bitmap allocation");
      if (owned->bitmap_padding_revision!=revision) {
        for (int y=0;y<view.height;++y) {
          if (!(y%256)) check();
          const auto row=view.bits+size_t(y)*view.stride;
          std::fill(row+view.width,row+view.stride,0);
        }
        owned->bitmap_padding_revision=revision;
      }
    }
    const auto scale=bitmap->Extended(LICE_EXT_GET_SCALING,nullptr);
    registration->bitmap_storage=[weak,bitmap,view,get,objects=&handles.objects,token,revision,scale]() -> void* {
      const auto object=objects->find(token);
      if (weak.expired() || object==objects->end() || object->second.revision!=revision ||
          get(bitmap)!=view.bits || bitmap->Extended(LICE_EXT_GET_SCALING,nullptr)!=scale ||
          bitmap_physical_extent(bitmap->getWidth(),scale)!=view.width ||
          bitmap_physical_extent(bitmap->getHeight(),scale)!=view.height ||
          bitmap->getRowSpan()!=view.stride || bitmap->isFlipped()!=view.flipped)
        throw Error("INVALID_HANDLE","Bitmap storage changed");
      return bitmap;
    };
    const auto id=external_token();
    handles.registrations.emplace(id,std::move(registration));
    return Json{{"view",{{"handle",id}}},{"width",view.width},{"height",view.height},
                {"rowSpan",view.stride},{"flipped",view.flipped}};
  }
  if (name=="Main_SaveProjectEx" && args.is_array() && args.size()==4) {
    if (check_undo_scope) check_undo_scope(name,project);
    const auto& settings=args[3];
    if (!settings.is_object() || settings.value("releaseMidiAttachments",Json())!=true ||
        settings.size()!=(settings.contains("media") ? 2 : 1))
      invalid("Expected releaseMidiAttachments: true with an optional media relocation request");
    if (!(access&16)) throw Error("PERMISSION_DENIED","Releasing MIDI attachments requires host UI access");
    Slot project_slot,path_slot;
    const auto& parameters=m.at("parameters");
    const auto target=decode<ReaProject*>(*this,args,parameters[0],0,project_slot);
    const auto path=decode<const char*>(*this,args,parameters[1],1,path_slot);
    const int options=integer(args[2],0,8);
    if (options!=0 && options!=8) invalid("Expected project save flags 0 or 8");
    const auto file=fs::u8path(path);
    std::error_code file_error;
    if (!file.is_absolute() || file.filename().empty() || !fs::is_directory(file.parent_path(),file_error) ||
        fs::is_directory(file,file_error))
      invalid("Expected an absolute project file path in an existing directory");
    const auto save=reinterpret_cast<decltype(sdk_Main_SaveProjectEx)>(host.native_function(e->name));
    check();
    ++calls;
    if (settings.contains("media")) {
      if (options!=8) invalid("Media relocation requires project save flag 8");
      return save_project_media(*this,file,settings.at("media"),host.native_function(e->name));
    }
    interact([&] {
      if (prepare_midi_save) prepare_midi_save();
      else handles.release_midi_for_save(project);
      check();
      save(target,path,options);
    });
    return nullptr;
  }
  if (!args.is_array() || args.size() != m["parameters"].size()) invalid("Wrong SDK argument count");
  if (m.contains("pointerPropertyReader")) {
    const auto& key=string_arg(args.back());
    const auto& properties=m.at("pointerProperties");
    const std::string selector=key.size()>6 && key.compare(0,6,"P_ENV:")==0 ? "P_ENV:" : key;
    if (key!="P_ENV:" && std::find(properties.begin(),properties.end(),selector)!=properties.end()) {
      auto property_args=args;
      property_args.push_back(nullptr);
      return call(m.at("pointerPropertyReader").get_ref<const std::string&>(),property_args,run);
    }
  }
  if (name=="GetSetProjectInfo_String" && (args[1]=="RENDER_STATS" || args[1]=="RENDER_STATS_SUMMARY")
      && args[2].is_string() && !args[2].get_ref<const std::string&>().empty() && (access & 258)!=258)
    throw Error("PERMISSION_DENIED","Running a render statistics action requires action and write access");
  if (name=="GetSetMediaItemTakeInfo" || name=="GetMediaItemTakeInfo_Value" || name=="SetMediaItemTakeInfo_Value") {
    const auto& key=string_arg(args[1]);
    if (name=="GetSetMediaItemTakeInfo" && key=="P_SOURCE") {
      if (!args[2].is_null() && call("SetMediaItemTake_Source",Json::array({args[0],args[2]}),run)!=true) return nullptr;
      return call("GetMediaItemTake_Source",Json::array({args[0]}),run);
    }
    if (key.find("_SPECEDIT:")!=std::string::npos) {
      bool mutates=key.find(":ADD")!=std::string::npos || key.find(":DELETE")!=std::string::npos ||
                   key.find(":SORT")!=std::string::npos || key.find("FREQ_ADD")!=std::string::npos || key.find("FREQ_DEL")!=std::string::npos;
      if (mutates && !(access & 2)) throw Error("PERMISSION_DENIED","Editing spectral data requires write access");
      if (name=="GetSetMediaItemTakeInfo") {
        const auto property_args=Json::array({args[0],key});
        if (!args.back().is_null() && !mutates) {
          auto setter_args=args;
          if (key.compare(0,11,"B_SPECEDIT:")==0 && args[2].is_boolean())
            setter_args[2]=args[2].get<bool>() ? 1.0 : 0.0;
          if (call("SetMediaItemTakeInfo_Value",setter_args,run)!=true) return nullptr;
        }
        auto result=call("GetMediaItemTakeInfo_Value",property_args,run);
        if (key.compare(0,11,"B_SPECEDIT:")==0 && result.is_number())
          return result.get<double>()!=0.0;
        return result;
      }
    }
  }
  struct RestoreProject {
    NativeTask& task;
    void* saved;
    unsigned selections;
    ~RestoreProject() { if (task.project_selections==selections) task.project=saved; }
  } restore{*this,project,project_selections};
  for (size_t i=0; i<args.size(); ++i) {
    if (m["parameters"][i]["type"]=="ReaProject*") {
      if (args[i].is_object() && args[i].contains("handle") && name!="SelectProjectInstance")
        project=resolve(args[i],"ReaProject*");
      break;
    }
    if (!args[i].is_object() || !args[i].contains("handle") || !args[i]["handle"].is_string()) continue;
    auto object=handles.objects.find(args[i]["handle"].get<std::string>());
    if (object!=handles.objects.end() && !object->second.project_token.empty())
      project=resolve(Json{{"handle",object->second.project_token}},"ReaProject*");
    break;
  }
  if (check_undo_scope) check_undo_scope(name,project);
  if (name=="GetSetRegionOrMarkerInfo") {
    const auto& key=string_arg(args[2]);
    const bool write=!args[3].is_null();
    if (write && !(access & 2)) throw Error("PERMISSION_DENIED","Changing marker properties requires write access");
    if (key=="P_NAME" || key=="GUID") {
      if (write && key=="GUID") invalid("The SDK marker GUID is read-only");
      auto value=call("GetSetRegionOrMarkerInfo_String",Json::array({args[0],args[1],key,args[3],write}),run);
      if (write) return value;
      return value.at("returnValue")==true ? value.at("out").at("stringNeedBig") : Json(nullptr);
    }
    if (write) {
      if (key.compare(0,2,"B_")==0 && args[3].is_boolean())
        return call("SetRegionOrMarkerInfo_Value",Json::array({args[0],args[1],key,args[3]==true ? 1.0 : 0.0}),run);
      return call("SetRegionOrMarkerInfo_Value",args,run);
    }
    return call("GetRegionOrMarkerInfo_Value",Json::array({args[0],args[1],key}),run);
  }
  if (name=="update_disk_counters") {
    bool producer=false;
    for (const auto& entry:handles.resources) {
      const auto& type=handles.objects.at(entry.first).type;
      if (type=="PCM_sink*" || type=="PCM_source*") {producer=true;break;}
    }
    if (!producer) invalid("No document-owned PCM source or sink");
    int read=integer(args[0],0,INT32_MAX);
    if (read || (args[1]!=-101010110 && args[1]!=-101010111)) integer(args[1],0,INT32_MAX);
  }
  if (name=="projectconfig_var_addr") {
    auto offset=reinterpret_cast<decltype(sdk_projectconfig_var_getoffs)>(host.native_function("projectconfig_var_getoffs"));
    if (args[1].is_object()) {
      const auto& edit=args[1];
      if (edit.size()!=2 || !edit.contains("offset") || !edit.contains("value"))
        invalid("Expected {offset, value} for a supported project configuration field");
      if (!(access&2)) throw Error("PERMISSION_DENIED","Project configuration changes require write access");
      const int requested=integer(edit.at("offset"),1,INT32_MAX);
      const auto matches=[&](const char* key,size_t size) {
        int bytes=0;
        return offset(key,&bytes)==requested && bytes==size;
      };
      const bool grid_visibility=matches("projshowgrid",sizeof(int));
      const bool grid_mode=matches("projgridframe",sizeof(int));
      const bool grouping=matches("projgroupover",sizeof(int));
      const bool locking=matches("projsellock",sizeof(int));
      if (grid_visibility || grid_mode || grouping || locking || matches("autoxfade",sizeof(int))) {
        if (!(access&256)) throw Error("PERMISSION_DENIED","Changing project toggles requires Native action access");
        static constexpr int frame=1,swing=8,measure=64,grid_base=frame|measure;
        const int setting=integer(edit.at("value"),0,locking?INT32_MAX:grid_mode?measure+swing:1);
        const auto valid_grid=[](int flags) { return !(flags&~(grid_base|swing)) && (flags&grid_base)!=grid_base; };
        if (grid_mode && !valid_grid(setting)) invalid("Expected grid flags 0, 1, 8, 9, 64 or 72");
        const auto address=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        const auto state=reinterpret_cast<decltype(sdk_GetToggleCommandStateEx)>(host.native_function("GetToggleCommandStateEx"));
        if (!state || !host.current_project) throw Error("NATIVE_UNAVAILABLE","Host project toggle state is unavailable");
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        const auto active=static_cast<ReaProject*>(host.current_project());
        if (!active) throw Error("PROJECT_CHANGED","No active project");
        if (target!=active && !(access&native_host_files))
          throw Error("PERMISSION_DENIED","Inactive project settings require host file access");
        const auto read=[&](ReaProject* tab) -> std::optional<int> {
          if (host.current_project()!=active) throw Error("PROJECT_CHANGED","The active project changed");
          const void* storage=address(tab,requested);
          if (!storage) return std::nullopt;
          int flags=0;
          std::memcpy(&flags,storage,sizeof(flags));
          return flags;
        };
        const auto foreground=read(active);
        if (!foreground) return nullptr;
        const auto before=target==active ? foreground : read(target);
        if (!before) return nullptr;
        const int mask=locking ? (*before^setting) : 1;
        int lock_action=1135;
        if (locking && mask && mask!=0x4000) {
          constexpr int actions[]={40573,40576,40585,40591,40588,40594,40579,40582,40597,40600,40629,41851,41854};
          if (mask&~0x5fff) invalid("Preserve unknown project lock bits");
          // Individual actions enable locking and cannot apply a compound mask in one step.
          if (!(*before&0x4000) || (mask&(mask-1))) {
            const auto refresh=reinterpret_cast<decltype(sdk_RefreshToolbar2)>(host.native_function("RefreshToolbar2"));
            void* storage=address(target,requested);
            if (!storage) return nullptr;
            std::memcpy(storage,&setting,sizeof(setting));
            if (target==active && refresh) {
              if (mask&0x4000) refresh(0,1135);
              for (int bit=0;bit<13;++bit)
                if (mask&(1<<bit)) refresh(0,actions[bit]);
            }
            return setting;
          }
          int bit=0;
          while ((1<<bit)!=mask) ++bit;
          lock_action=actions[bit];
        }
        int current=*before;
        const auto apply=[&](int toggle,int bit,int expected) {
          const auto confirm=[&](int flags) {
            if (!bit || (locking && bit!=0x4000 && target!=active)) return;
            if (state(0,toggle)!=int(bool(flags&bit)!=grouping))
              throw Error("NATIVE_RESULT","Host toggle action and project setting disagree");
          };
          confirm(target==active ? current : *foreground);
          if (current==expected) return;
          call("Main_OnCommandEx",Json::array({toggle,0,args[0]}),run);
          if (target!=active && (read(active)!=foreground || resolve(args[0],"ReaProject*")!=target))
            throw Error("NATIVE_RESULT","Toggle action changed the wrong project");
          if (read(target)!=expected)
            throw Error("NATIVE_RESULT","Host did not apply the project toggle change");
          current=expected;
          confirm(target==active ? current : *foreground);
        };
        if (grid_mode) {
          if (!valid_grid(current)) invalid("Cannot replace unknown grid flags");
          // Frame and measure replace each other. Swing is an independent toggle.
          const int base=setting&grid_base;
          if ((current&grid_base)!=base) {
            const int bit=base ? base : (current&grid_base);
            apply(bit==frame ? 41885 : 40725,bit,base|(current&swing));
          }
          if (current!=setting) apply(42304,swing,setting);
        } else {
          apply(grouping ? 1156 : locking ? lock_action : grid_visibility ? 40145 : 40041,
                mask,locking ? setting : ((*before&~mask)|setting));
        }
        return current;
      }
      if (matches("projmetroen",sizeof(int))) {
        constexpr int metronome_flags=31;
        const int setting=integer(edit.at("value"),0,metronome_flags);
        const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        auto storage=get(target,requested);
        if (!storage) return nullptr;
        int current=0;
        std::memcpy(&current,storage,sizeof(current));
        const int next=(current&~metronome_flags)|setting;
        std::memcpy(storage,&next,sizeof(next));
        return next;
      }
      const bool record_mode=matches("projrecmode",sizeof(int));
      if (record_mode || matches("projripedit",sizeof(int))) {
        const int setting=integer(edit.at("value"),0,2);
        constexpr int ripple_actions[]={40309,40310,40311};
        constexpr int record_actions[]={40253,40252,40076};
        const auto actions=record_mode ? record_actions : ripple_actions;
        call("Main_OnCommandEx",Json::array({actions[setting],0,args[0]}),run);
        const auto applied=call(name,Json::array({args[0],requested}),run);
        if (record_mode && applied!=setting)
          throw Error("NATIVE_RESULT","Host did not apply the project recording mode");
        return applied;
      }
      if (matches("projtimeoffs",sizeof(double))) {
        const double setting=finite(edit.at("value"));
        if (std::abs(setting)>86400000) invalid("Project time offset exceeds the supported range");
        const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        const auto elapsed=reinterpret_cast<decltype(sdk_GetProjectTimeOffset)>(host.native_function("GetProjectTimeOffset"));
        if (!elapsed) throw Error("NATIVE_UNAVAILABLE","Host project time-offset query is unavailable");
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        auto* storage=get(target,requested);
        if (!storage) return nullptr;
        double previous=0;
        std::memcpy(&previous,storage,sizeof(previous));
        if (!std::isfinite(previous) || previous!=elapsed(target,false))
          throw Error("NATIVE_UNAVAILABLE","Host did not confirm the project time-offset field");
        std::memcpy(storage,&setting,sizeof(setting));
        const double actual=elapsed(target,false);
        if (actual!=setting) {
          std::memcpy(storage,&previous,sizeof(previous));
          throw Error("NATIVE_RESULT","Host did not apply the project time offset");
        }
        return encode(actual);
      }
      if (matches("projmeasoffs",sizeof(int))) {
        const int setting=integer(edit.at("value"),-1000000,1000000);
        const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        const auto redraw=reinterpret_cast<decltype(sdk_UpdateTimeline)>(host.native_function("UpdateTimeline"));
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        auto* storage=get(target,requested);
        if (!storage) return nullptr;
        std::memcpy(storage,&setting,sizeof(setting));
        if (redraw && host.current_project && host.current_project()==target)
          interact([&]{redraw();});
        return setting;
      }
      if (matches("projbpm",sizeof(double))) {
        const auto setting=finite(edit.at("value"));
        if (setting<1 || setting>960) invalid("Expected a project tempo between 1 and 960 BPM");
        const auto address=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        const auto count=reinterpret_cast<decltype(sdk_CountTempoTimeSigMarkers)>(host.native_function("CountTempoTimeSigMarkers"));
        const auto signature=reinterpret_cast<decltype(sdk_GetProjectTimeSignature2)>(host.native_function("GetProjectTimeSignature2"));
        const auto change=reinterpret_cast<decltype(sdk_SetCurrentBPM)>(host.native_function("SetCurrentBPM"));
        const auto validate=reinterpret_cast<decltype(sdk_ValidatePtr2)>(host.native_function("ValidatePtr2"));
        if (!count || !signature || !change || !validate)
          throw Error("NATIVE_UNAVAILABLE","Host project tempo settings are unavailable");
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        const auto read=[&]() -> std::optional<double> {
          if (!validate(nullptr,target,"ReaProject*"))
            throw Error("INVALID_HANDLE","Project closed during the tempo update");
          const auto* storage=address(target,requested);
          if (!storage) return std::nullopt;
          double stored=0,bpm=0,bpi=0;
          std::memcpy(&stored,storage,sizeof(stored));
          signature(target,&bpm,&bpi);
          if (!std::isfinite(stored) || stored!=bpm)
            throw Error("NATIVE_RESULT","Host tempo does not match the project configuration field");
          return stored;
        };
        const auto base=read();
        if (!base) return nullptr;
        bool update_first=false;
        int num=0,den=0;
        bool ramp=false;
        if (count(target)!=0) {
          const auto cursor=reinterpret_cast<decltype(sdk_GetCursorPositionEx)>(host.native_function("GetCursorPositionEx"));
          const auto state=reinterpret_cast<decltype(sdk_GetPlayStateEx)>(host.native_function("GetPlayStateEx"));
          const auto marker=reinterpret_cast<decltype(sdk_GetTempoTimeSigMarker)>(host.native_function("GetTempoTimeSigMarker"));
          double time=0,beat=0,bpm=0;
          int bar=0;
          if (!cursor || !state || !marker || state(target)!=0 ||
              !marker(target,0,&time,&bar,&beat,&bpm,&num,&den,&ramp) || time!=0 || bpm!=*base)
            invalid("A tempo map requires stopped playback and a matching first point at zero");
          update_first=cursor(target)!=0;
        }
        if (update_first) {
          // SetCurrentBPM would edit or insert a point at the cursor.
          const auto set=reinterpret_cast<decltype(sdk_SetTempoTimeSigMarker)>(host.native_function("SetTempoTimeSigMarker"));
          if (!set) throw Error("NATIVE_UNAVAILABLE","Host tempo marker editing is unavailable");
          bool applied=false;
          interact([&]{applied=set(target,0,0,-1,-1,setting,num,den,ramp);});
          if (!applied) throw Error("NATIVE_RESULT","Host rejected the first tempo marker update");
        } else interact([&]{change(target,setting,false);});
        const auto actual=read();
        return actual ? encode(*actual) : Json(nullptr);
      }
      const bool project_limit_length=matches("projmaxlen",sizeof(double));
      const bool project_limit_enabled=matches("projmaxlenuse",sizeof(int));
      if (project_limit_length || project_limit_enabled) {
        const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        auto* storage=get(target,requested);
        if (!storage) return nullptr;
        if (project_limit_length) {
          const double seconds=finite(edit.at("value"));
          if (seconds<0 || seconds>86400000) invalid("Project playback limit exceeds the supported time range");
          std::memcpy(storage,&seconds,sizeof(seconds));
          return encode(seconds);
        }
        const int enabled=integer(edit.at("value"),0,1);
        std::memcpy(storage,&enabled,sizeof(enabled));
        return enabled;
      }
      const bool frame_base=matches("projfrbase",sizeof(int));
      const bool frame_mode=matches("projfrdrop",sizeof(int));
      if (frame_base || frame_mode) {
        const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        const auto rate=reinterpret_cast<decltype(sdk_TimeMap_curFrameRate)>(host.native_function("TimeMap_curFrameRate"));
        if (!rate) throw Error("NATIVE_UNAVAILABLE","Host project frame-rate query is unavailable");
        // REAPER stores larger bases but caps the effective rate before the 1000/1001 adjustment.
        const int setting=integer(edit.at("value"),frame_base ? 1 : 0,frame_base ? 10000 : 2);
        int other_size=0;
        const int other=offset(frame_base ? "projfrdrop" : "projfrbase",&other_size);
        if (other<=0 || other==requested || other_size!=sizeof(int))
          throw Error("NATIVE_UNAVAILABLE","Host project frame-rate offsets could not be confirmed");
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        auto* storage=get(target,requested);
        const auto* companion=get(target,other);
        if (!storage || !companion) return nullptr;
        if (storage==companion) throw Error("NATIVE_UNAVAILABLE","Host frame-rate offsets refer to the same field");
        int previous=0, other_value=0;
        std::memcpy(&previous,storage,sizeof(previous));
        std::memcpy(&other_value,companion,sizeof(other_value));
        const auto confirmed=[&](int base,int mode) {
          if (base<1 || mode<0 || mode>2) return false;
          bool drop=false;
          const double fps=rate(target,&drop);
          const double expected=mode==0 ? base : double(base)*1000/1001;
          return std::abs(fps-expected)<=expected*1e-12 && drop==(mode==1);
        };
        if (!confirmed(frame_base ? previous : other_value,frame_base ? other_value : previous))
          throw Error("NATIVE_UNAVAILABLE","Host project frame-rate settings could not be confirmed");
        std::memcpy(storage,&setting,sizeof(setting));
        if (!confirmed(frame_base ? setting : other_value,frame_base ? other_value : setting)) {
          std::memcpy(storage,&previous,sizeof(previous));
          throw Error("NATIVE_RESULT","Host did not apply the project frame-rate setting");
        }
        return setting;
      }
      const bool sample_rate=matches("projsrate",sizeof(int));
      const bool rate_enabled=matches("projsrateuse",sizeof(int));
      const bool render_rate_offset=matches("projrendersrate",sizeof(int));
      const bool render_channels_offset=matches("projrendernch",sizeof(int));
      const bool render_dither=matches("projrenderdither",sizeof(int));
      const bool render_settings=matches("projrenderstems",sizeof(int));
      const bool render_add_to_project=matches("projrenderaddtoproj",sizeof(int));
      if (sample_rate || rate_enabled || render_rate_offset || render_channels_offset || render_dither ||
          render_settings || render_add_to_project) {
        const auto change=reinterpret_cast<decltype(sdk_GetSetProjectInfo)>(host.native_function("GetSetProjectInfo"));
        if (!change) throw Error("NATIVE_UNAVAILABLE","Host project settings are unavailable");
        const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
        Slot scope;
        const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        const auto read=[&](int index) -> std::optional<int> {
          const auto address=get(target,index);
          if (!address) return std::nullopt;
          int value=0;
          std::memcpy(&value,address,sizeof(value));
          return value;
        };
        bool render_rate=false, render_channels=false;
        if (render_rate_offset || render_channels_offset) {
          int other_size=0;
          const auto other=offset(render_rate_offset ? "projrendernch" : "projrendersrate",&other_size);
          const auto first=read(requested);
          const auto second=other>0 && other!=requested && other_size==sizeof(int) ? read(other) : std::nullopt;
          const auto rate=change(target,"RENDER_SRATE",0,false);
          const auto channels=change(target,"RENDER_CHANNELS",0,false);
          if (first && second) {
            render_rate=*first==rate && *second==channels;
            render_channels=*first==channels && *second==rate;
          }
          if (render_rate==render_channels)
            throw Error("NATIVE_UNAVAILABLE","Host render-rate and channel offsets could not be distinguished");
        }
        const char* key=sample_rate ? "PROJECT_SRATE" : rate_enabled ? "PROJECT_SRATE_USE" :
          render_rate ? "RENDER_SRATE" : render_channels ? "RENDER_CHANNELS" :
          render_settings ? "RENDER_SETTINGS" : render_add_to_project ? "RENDER_ADDTOPROJ" : "RENDER_DITHER";
        if (render_dither || render_settings || render_add_to_project) {
          const auto current=read(requested);
          if (!current || *current!=change(target,key,0,false))
            throw Error("NATIVE_UNAVAILABLE","Host project offset did not match the render setting");
        }
        constexpr int documented_render_flags=(1<<21)-1;
        const auto setting=integer(edit.at("value"),render_channels ? 1 : 0,
          rate_enabled ? 1 : render_channels ? 128 : render_dither ? 31 :
          render_add_to_project ? 3 : render_settings ? documented_render_flags : render_rate ? 1536000 : 768000);
        if (sample_rate && setting && setting<1000) invalid("Expected zero or a project sample rate of at least 1000 Hz");
        ++calls;
        change(target,key,setting,true);
        const auto value=read(requested);
        if ((render_settings || render_add_to_project) && (!value || *value!=change(target,key,0,false)))
          throw Error("NATIVE_RESULT","Host render settings did not match the project offset");
        return value ? Json(*value) : Json(nullptr);
      }
      const bool swing=matches("projgridswing",sizeof(double));
      if (!swing && !matches("projgriddiv",sizeof(double))) invalid("Expected a writable project configuration offset");
      double grid_value=finite(edit.at("value"));
      if (swing ? (grid_value<-1 || grid_value>1) : (grid_value<1./1024 || grid_value>64))
        invalid("Invalid project grid value");
      if (!swing) grid_value/=4;
      const auto change=reinterpret_cast<decltype(sdk_GetSetProjectGrid)>(host.native_function("GetSetProjectGrid"));
      if (!change) throw Error("NATIVE_UNAVAILABLE","Host grid setting is unavailable");
      Slot scope;
      const auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
      check();
      ++calls;
      change(target,true,swing ? nullptr : &grid_value,nullptr,swing ? &grid_value : nullptr);
      const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
      const auto value=get(target,requested);
      if (!value) return nullptr;
      double actual=0;
      std::memcpy(&actual,value,sizeof(actual));
      return encode(actual);
    }
    int size=0, idx=offset("__metronome_ptr",&size);
    if (idx<0 || size!=sizeof(PCM_source*) || args[1]!=idx) {
      const auto requested=integer(args[1],0,INT32_MAX);
      const auto get=reinterpret_cast<decltype(sdk_projectconfig_var_addr)>(host.native_function(name.c_str()));
      for (const auto* field:{"projtimemode","projtimemode2","projtimeoffs","projmeasoffs","projshowgrid","autoxfade",
                              "projmetroen","projrecmode","tempoenvtimelock","projgriddiv","projsrate","projgridframe",
                              "projgridmin","projsellock","projripedit","projtakelane","projgroupsel","projgroupover",
                              "tempoenvmin","tempoenvmax","projsrateuse","projgridswing","projmaxlen","projmaxlenuse",
                              "projrenderstems","projrendernch","projrendersrate","projfrbase","projfrdrop","defpitchcfg",
                              "projrenderdither","projrenderaddtoproj","projvidflags","projbpm"}) {
        size=0;
        if (offset(field,&size)!=requested || !size) continue;
        Slot scope;
        auto target=decode<ReaProject*>(*this,args,m["parameters"][0],0,scope);
        check();
        ++calls;
        const auto value=get(target,requested);
        if (!value) return nullptr;
        const std::string_view key=field;
        const bool real=key=="projtimeoffs" || key=="projgriddiv" || key=="projgridswing" ||
          key=="projmaxlen" || key=="projbpm";
        if (real && size==sizeof(double)) {
          double result;
          std::memcpy(&result,value,sizeof(result));
          return encode(result);
        }
        if (!real && size==sizeof(int)) {
          int result;
          std::memcpy(&result,value,sizeof(result));
          return result;
        }
        throw Error("NATIVE_RESULT","Unexpected project configuration field size");
      }
      invalid("Expected a documented project configuration offset");
    }
  }
  if (name=="plugin_getapi" && args[0].is_object()) {
    const auto& query=args[0];
    const auto mode=query.value("mode",Json());
    const bool invoke=mode=="invoke";
    const bool published=query.contains("provider");
    const bool alias=query.contains("sdkName");
    if (!query.contains("name") || (invoke ? (published && alias) || query.size()!=((published || alias) ? 4u : 3u) ||
        !query.contains("args") || !query.at("args").is_array() : query.size()!=2 || mode!="present"))
      invalid("Expected {name, mode: 'present'} or {name, mode: 'invoke', args} with optional provider or sdkName");
    if (!(access&512)) throw Error("PERMISSION_DENIED","Checking a native export requires host configuration access");
    const auto& symbol=string_arg(query.at("name"));
    auto get=reinterpret_cast<decltype(sdk_plugin_getapi)>(host.native_function(name.c_str()));
    check();
    ++calls;
    if (!invoke) return get(symbol.c_str())!=nullptr;
    if ((access&(2|256))!=(2|256)) throw Error("PERMISSION_DENIED","Calling a native export requires Native write and registration access");
    if (alias) {
      const auto& target=string_arg(query.at("sdkName"));
      const auto live=get(symbol.c_str());
      if (target==name || !lookup(target) || !live || get(target.c_str())!=live || host.native_function(target.c_str())!=live)
        throw Error("NATIVE_UNAVAILABLE","The alias does not match a live bound SDK function");
      return call(target,query.at("args"),run);
    }
    std::shared_ptr<void> provider;
    if (published) {
      provider=retain_published_native_object(*this,Json{{"provider",query.at("provider")}},REAWEB_NATIVE_API,"provider");
    } else {
      const auto live=get(symbol.c_str());
      if (symbol!=name && lookup(symbol) && live && host.native_function(symbol.c_str())==live)
        return call(symbol,query.at("args"),run);
      const auto owned=std::find_if(handles.registrations.begin(),handles.registrations.end(),[&](const auto& registration) {
        return registration.second->native_export && registration.second->name==symbol && registration.second->address==live;
      });
      if (owned==handles.registrations.end()) throw Error("NATIVE_UNAVAILABLE","The native export requires a published ABI");
      provider=owned->second->native_export;
    }
    const auto& api=*static_cast<const ReaWeb_NativeApi*>(provider.get());
    if (get(symbol.c_str())!=api.address) throw Error("NATIVE_UNAVAILABLE","The published descriptor does not match the live SDK export");
    const auto input=query.at("args").dump();
    if (input.size()>native_buffer_capacity) throw Error("NATIVE_DATA_LIMIT","Native export arguments exceed the byte limit");
    std::vector<char> output(native_buffer_capacity);
    const int length=api.invoke(api.user,input.data(),static_cast<int>(input.size()),output.data(),static_cast<int>(output.size()));
    check();
    if (length<1 || static_cast<size_t>(length)>output.size()) throw Error("NATIVE_RESULT","Native export returned an invalid result length");
    auto result=Json::parse(output.begin(),output.begin()+length,nullptr,false);
    if (result.is_discarded()) throw Error("NATIVE_RESULT","Native export returned invalid JSON");
    return result;
  }
  if (name=="set_config_var_string" && !(access & native_shared_state)) {
    if (args[2]==3) throw Error("PERMISSION_DENIED","Direct INI updates require shared state access");
    const auto& key=string_arg(args[0]);
    char value[256]{};
    auto get=reinterpret_cast<decltype(sdk_get_config_var_string)>(host.native_function("get_config_var_string"));
    if (key.empty() || key.size()>96 || key.front()=='_' || !get(key.c_str(),value,sizeof(value))) invalid("Unknown or internal configuration setting");
    auto numeric=[](const std::string& text) {
      if (text.empty() || text.size()>64 || text.find_first_not_of("0123456789+-.eE")!=text.npos) return false;
      char* end=nullptr;
      const double n=std::strtod(text.c_str(),&end);
      return end==text.c_str()+text.size() && std::isfinite(n);
    };
    if (!numeric(value) || !numeric(string_arg(args[1]))) invalid("Expected an existing numeric setting and a finite numeric value");
  }
  if (name == "StuffMIDIMessage" || name == "SendMIDIMessageToHardware") {
    const bool full=(access & native_midi_messages)!=0;
    if (name == "StuffMIDIMessage") {
      const int mode=integer(args[0],0,INT32_MAX);
      if (!full && mode!=0 && mode!=2) invalid("Extended MIDI mode requires the MIDI message grant");
      if (mode==1 && !(access & 256)) throw Error("PERMISSION_DENIED","Control input requires the action grant");
      if (mode>=16 && !(access & 128)) throw Error("PERMISSION_DENIED","Hardware output requires the device output grant");
      if (mode>=3 && mode<16) invalid("Unknown SDK MIDI mode");
      if (mode>=16) {
        auto count=reinterpret_cast<decltype(sdk_GetNumMIDIOutputs)>(host.native_function("GetNumMIDIOutputs"));
        if (!count || mode-16>=count()) invalid("Unknown MIDI output");
      }
      integer(args[1],0x80,full ? 255 : 0x9f);
      integer(args[2],0,full ? 255 : 127); integer(args[3],0,full ? 255 : 127);
    } else {
      auto count=reinterpret_cast<decltype(sdk_GetNumMIDIOutputs)>(host.native_function("GetNumMIDIOutputs"));
      integer(args[0],0,count()-1);
      auto& msg=args[1];
      int size=integer(args[2],1,65536);
      if (!msg.is_array() || msg.size()!=static_cast<size_t>(size)) invalid("MIDI packet length mismatch");
      if (!full) {
        if (size!=3) invalid("Expected a three-byte note message");
        integer(msg[0],0x80,0x9f);
        integer(msg[1],0,127); integer(msg[2],0,127);
      }
    }
  }
  if (!(access & native_host_files) && (name == "SetMediaItemTake_Source" || name == "CalculateNormalization" || name == "HiresPeaksFromSource")) {
    bool transfer=name == "SetMediaItemTake_Source";
    auto& h=args[transfer?1:0];
    resolve(h,"PCM_source*");
    auto it=handles.resources.find(h["handle"].get<std::string>());
    if (it==handles.resources.end()) throw Error("INVALID_HANDLE","Expected a document-owned PCM source");
    auto owner=std::get_deleter<OwnedResource>(it->second);
    if (!owner) throw Error("INVALID_HANDLE","Unknown source owner");
    if (transfer) {
      if (!owner->transferable || it->second.use_count()!=1) invalid("Transfer requires an unshared source created by type");
    } else {
      double start, end;
      if (name == "HiresPeaksFromSource") {
        start = time_field(args[1]);
        end = start + double(bounded_field(args[1],"points",1,8192))/peak_rate(args[1]);
        if (!owner->snapshot || owner->snapshot->seconds>0.25 || start<0 || end>owner->snapshot->seconds)
          invalid("Peak reads require a WAV snapshot no longer than 250 ms and an interval inside it");
      } else {
        if (!owner->snapshot && !owner->immutable_decoder)
          invalid("Normalization requires a WAV snapshot or a managed immutable decoder");
        const auto source=static_cast<PCM_source*>(it->second.get());
        const auto duration=owner->snapshot ? owner->snapshot->seconds : source->GetLength();
        start=finite(args[3]);
        end=finite(args[4]);
        if (start==0.0 && end==0.0) end=duration;
        if (!std::isfinite(duration) || start<0 || end<start || end>duration)
          invalid("Normalization requires an interval inside the immutable source");
      }
    }
  }
  if (name == "joystick_getaxis" || name == "joystick_getpov") {
    auto device = static_cast<joystick_device*>(resolve(args[0],"joystick_device*"));
    int axes=0, povs=0;
    auto info = reinterpret_cast<decltype(sdk_joystick_getinfo)>(host.native_function("joystick_getinfo"));
    info(device,&axes,&povs);
    const int index=integer(args[1],INT32_MIN,INT32_MAX);
    if (name=="joystick_getpov" && (index<0 || index>=povs)) {
      check();
      ++calls;
      return 655.35;
    }
    if (name=="joystick_getaxis") integer(args[1],0,axes-1);
  }
  if (name == "CalculatePeaks" || name == "CalculatePeaksFloatSrcPtr") {
    auto& a = args[0]; auto& b = args[1];
    int channels = bounded_field(a,"channels",1,64), rate = bounded_field(a,"rate",1,768000);
    const double peakrate=peak_rate(b,rate);
    const int points=bounded_field(b,"points",1,8192/channels);
    const double extent=double(points)*channels*rate;
    if (!a.contains("samples")) invalid("Expected interleaved PCM samples");
    const auto& samples=a.at("samples");
    const auto sample_count=samples.is_object() ? double(bounded_field(samples,"frames",1,INT32_MAX))*channels
                                              : samples.is_array() ? samples.size() : 0;
    if (bounded_field(b,"channels",1,64) != channels || time_field(a) != time_field(b) ||
        std::abs(sample_count*peakrate-extent)>4*std::numeric_limits<double>::epsilon()*extent)
      invalid("PCM and peak blocks must span the same interval");
  }
  if (m.contains("writeWhen") && args.at(m["writeWhen"].get<int>()) != false && !(access & 2))
    throw Error("PERMISSION_DENIED", "The requested SDK mode requires a write grant");
  if (m.contains("destroy") && (!args[0].is_object() || !args[0].contains("handle") || !args[0]["handle"].is_string() ||
      !handles.resources.count(args[0]["handle"].get_ref<const std::string&>())))
    throw Error("INVALID_HANDLE", "Only a document-owned resource can be destroyed");
  if (name == "LICE__DrawText") {
    auto& text = string_arg(args[2]);
    integer(args[3], -1, static_cast<int>(text.size()));
    constexpr uint32_t text_flags=0xc00087ffu;
    const auto flags=uint32(args[5]);
    if (flags&~text_flags) invalid("Unsupported WDL text layout flags");
  }
  if (name == "stringToGuid" && !guid_text(string_arg(args[0]))) invalid("Invalid GUID");
  if (name == "TimeMap_GetMetronomePattern" && !args[2].is_null()) {
    const auto& pattern = string_arg(args[2]);
    if (pattern.compare(0,4,"SET:") == 0) {
      if (!(access & 2)) throw Error("PERMISSION_DENIED", "Changing the metronome pattern requires write access");
      auto sig = reinterpret_cast<decltype(sdk_TimeMap_GetTimeSigAtTime)>(host.native_function("TimeMap_GetTimeSigAtTime"));
      int num=0, den=0;
      double tempo=0;
      sig(static_cast<ReaProject*>(project), finite(args[1]), &num, &den, &tempo);
      size_t beats=0;
      for (size_t i=4;i<pattern.size();) {
        if (pattern[i]=='(' && i+4<pattern.size() && pattern[i+4]==')' &&
            pattern.find_first_not_of("ABCD.",i+1)==i+4) {
          beats+=2;
          i+=5;
        } else if (pattern[i]=='A' || pattern[i]=='B' || pattern[i]=='C' || pattern[i]=='D' || pattern[i]=='.') {
          ++beats;
          ++i;
        } else invalid("Expected A-D, a skipped beat, or a parenthesized triplet");
      }
      if (num<=0 || beats!=static_cast<size_t>(num))
        invalid("Metronome pattern must match the time signature numerator");
    } else if (!pattern.empty() && pattern != "EXTENDED") invalid("Unknown metronome query mode");
  }
  if (!(access & native_shared_state) && name == "SetExtState" && args[3] == true && string_arg(args[2]).find_first_of("\r\n") != std::string::npos)
    invalid("Persistent SDK state must fit on one line");
  if (name == "AdvancePlaybackPosition") {
    const int frames=integer(args[5],1,INT32_MAX);
    const double rate=finite(args[4]), start=finite(args[1]);
    if (rate<=0 || !std::isfinite(start+frames/rate))
      invalid("Expected a positive sample rate with a finite transport step");
    const double distance=std::round((finite(args[2])-start)*rate);
    if (!std::isfinite(distance) || distance<INT32_MIN || distance>INT32_MAX)
      invalid("Predicted transport step must fit in an SDK sample count");
  }
  if (m.contains("ranges") && (!m.contains("rangeWhen") || args.at(m["rangeWhen"].get<int>()) == true)) {
    const auto& ranges = m["ranges"];
    size_t index = m.at("rangeKey");
    const auto& key = args[index];
    if (!key.is_string() || !ranges.contains(key.get_ref<const std::string&>())) invalid("Unsupported parameter key");
    auto& bounds = ranges[key.get_ref<const std::string&>()];
    auto& value = args[index+1];
    if (!value.is_number() || value.get<double>() < bounds[0].get<double>() || value.get<double>() > bounds[1].get<double>())
      invalid("Value outside attribute range");
  }
  if ((name == "TrackFX_SetParamNormalized" || name == "TakeFX_SetParamNormalized") && (!args[3].is_number() || args[3].get<double>() < 0 || args[3].get<double>() > 1))
    invalid("Expected normalized value in 0..1");
  if (!(access & native_host_files) && (name=="image_resolve_fn" || name=="resolve_fn" || name=="resolve_fn2")) {
    const auto expected=app_path(handles.app_root,string_arg(args[0]));
    const auto& params=m.at("parameters");
    Slot slots[4];
    decode<char*>(*this,args,params[1],1,slots[1]);
    auto& buffer=slots[1].buffer;
    auto full_args=args;
    full_args[1]=nullptr;
    full_args[2]=std::max(buffer.size(),expected.size()+1);
    const auto full=e->invoke(*this,full_args,m,host.native_function(e->name));
    const auto& path=full.at("out").at("out").get_ref<const std::string&>();
    const auto resolved=fs::u8path(path);
    if (!resolved.is_absolute() || resolved.lexically_normal()!=fs::u8path(expected))
      throw Error("NATIVE_RESULT","Host path resolution left the requested file");
    std::copy_n(path.begin(),std::min(path.size(),buffer.size()-1),buffer.begin());
    check();
    return outputs(*this,params,args,slots,nullptr);
  }
  auto result = e->invoke(*this, args, m, host.native_function(e->name));
  if (name=="LICE__resize" && result==true)
    ++handles.objects.at(args[0].at("handle").get_ref<const std::string&>()).revision;
  check();
  return result;
}
}
