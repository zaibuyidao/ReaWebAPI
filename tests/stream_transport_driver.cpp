#include "runtime/native_stream.hpp"
#include <iostream>
#include <thread>
using namespace reaweb;

// The 4K test connects both Web clients before publishing. A native view
// sharing that stream must receive each packet without pinning its wire buffer.
struct MixedVideoProbe final : VideoPresenter {
  struct Input final : VideoPresentationSource {
    std::atomic<uint64_t> received{0};
    std::atomic<bool> invalid{false};
    void submit(const VideoPresentationFrame& frame) override {
      if (frame.storage || frame.sequence != received + 1 || !frame.data || frame.bytes != 3840 * 2160 * 4 ||
          frame.data[0] != frame.sequence || frame.data[frame.bytes - 1] != frame.sequence)
        invalid = true;
      ++received;
    }
  };
  std::shared_ptr<Input> input = std::make_shared<Input>();
  std::atomic<bool> stopped{false};
  std::shared_ptr<VideoPresentationSource> source() const override { return input; }
  void layout(const Json&) override {}
  Json diagnostics() const override { return Json::object(); }
  bool closed() const override { return stopped; }
  void invalidate() noexcept override { stopped = true; }
};

int main(int argc,char** argv) {
  const bool timing_packets=argc>1 && std::string(argv[1])=="timing";
  const bool audio_burst = argc > 1 && std::string(argv[1]) == "audio-burst";
  const auto kind = audio_burst ? REAWEB_AUDIO : REAWEB_FRAME;
  const bool video=argc>1 && std::string(argv[1]).rfind("video",0)==0;
  const bool dynamic_video=argc>1 && std::string(argv[1]).rfind("video-dynamic",0)==0;
  const bool shared_video=argc>1 && (std::string(argv[1])=="video-shared" || std::string(argv[1])=="video-dynamic-shared");
  const bool pressure=argc>1 && std::string(argv[1])=="video-pressure";
  const bool max_frame=argc>1 && std::string(argv[1])=="frame-max";
  const bool video_4k = argc > 1 && std::string(argv[1]) == "video-4k";
  const bool jitter=argc>2 && std::string(argv[2])=="jitter";
  const bool burst=argc>2 && std::string(argv[2])=="burst";
  const char* name = audio_burst ? "test.audio" : video ? "reaweb.video.project.test" : "test.frame";
  StreamHub hub; ReaWeb_StreamDesc desc{}; desc.size = sizeof(desc); desc.abi_version = 1;
  desc.format = REAWEB_PIXEL_RGBA8; desc.width = 240; desc.height = 160; desc.stride = 960;
  if(video) { desc.width=1280;desc.height=720;desc.stride=5120; }
  if (video_4k) { desc.width=3840;desc.height=2160;desc.stride=15360; }
  if(argc>1 && std::string(argv[1])=="video-small") { desc.width=4;desc.height=4;desc.stride=16; }
  if(argc>1 && std::string(argv[1])=="video-medium") { desc.width=64;desc.height=64;desc.stride=256; }
  if(max_frame) { desc.width=2048;desc.height=2048;desc.stride=8192; }
  if(dynamic_video) { desc.width=4;desc.height=4;desc.stride=16; }
  desc.max_bytes = desc.stride * desc.height; desc.capacity = 3; desc.update_rate = 60;
  if(pressure) { desc.width=3840;desc.height=2160;desc.stride=15360;desc.max_bytes=desc.stride*desc.height; }
  if (audio_burst) {
    desc = {};
    desc.size = sizeof(desc); desc.abi_version = 1; desc.format = REAWEB_FLOAT32;
    desc.channels = 2; desc.sample_rate = 48000; desc.block_frames = 256;
    desc.max_bytes = desc.channels * desc.block_frames * sizeof(float); desc.capacity = 16;
  }
  uint64_t handle = 0;
  const auto created=timing_packets?hub.create_jsfx(REAWEB_FRAME,name,&desc,&handle,1,0,{{"sessionId","test"}}):hub.create(kind,name,&desc,&handle,video,{{"dynamicResolution",dynamic_video}});
  if(created)return 1;
  struct Memory : VideoMemory {
    std::vector<unsigned char> storage;
    explicit Memory(uint32_t bytes) : storage(size_t(bytes) * 2) { data = storage.data(); frame_bytes = bytes; }
  };
  const VideoMemoryFactory memory = shared_video || pressure ? VideoMemoryFactory([](const std::string&, uint32_t bytes) { return std::make_shared<Memory>(bytes); }) : VideoMemoryFactory{};
  auto tickets = Json::array({hub.attach(name, 1, 0, "http://127.0.0.1:9000", memory), hub.attach(name, timing_packets?1:2, 0, "http://127.0.0.1:9000")});
  if(pressure) for(int window=3;window<=8;++window) tickets.push_back(hub.attach(name,window,0,"http://127.0.0.1:9000"));
  std::shared_ptr<MixedVideoProbe> probe;
  if (video_4k && jitter) {
    probe = std::make_shared<MixedVideoProbe>();
    hub.attach_video_presenter(name, 3, 0, "http://127.0.0.1:9000", [&](const Json&) { return probe; });
  }
  std::cout << tickets.dump() << std::endl;
  if (max_frame || video_4k || audio_burst) {
    std::string command;
    if (!std::getline(std::cin, command) || command != "start") return 3;
  }
  std::vector<unsigned char> pixels(desc.max_bytes);
  auto begin = std::chrono::steady_clock::now();
  unsigned published = 0;
  auto publish = [&](unsigned sequence) {
    const VideoFrameLayout layouts[] = {{4,4,16},{16,8,64},{8,16,32},{2,2,8}};
    const auto layout = layouts[sequence % 4];
    if(dynamic_video) pixels.resize(size_t(layout.stride)*layout.height);
    std::fill(pixels.begin(), pixels.end(), static_cast<unsigned char>(sequence));
    const StreamBuffer::Timing timing{99,9007199254740992ULL+sequence,17,0.5,1,true};
    const auto status = hub.publish(REAWEB_FRAME, handle, pixels.data(), static_cast<uint32_t>(pixels.size()), sequence, sequence / 60.0,timing_packets?&timing:nullptr,video && sequence % 3 == 1,nullptr,dynamic_video?&layout:nullptr);
    // Jitter mode publishes on demand and must deliver each requested frame.
    if (status != REAWEB_OK && (jitter || status != REAWEB_BUFFER_FULL)) {
      std::cerr << "Frame " << sequence << " publication failed: " << status << std::endl;
      return false;
    }
    if (status == REAWEB_OK) ++published;
    return true;
  };
  if (audio_burst) {
    for (unsigned sequence = 1; sequence <= desc.capacity; ++sequence) {
      std::fill(pixels.begin(), pixels.end(), static_cast<unsigned char>(sequence));
      if (hub.publish(kind, handle, pixels.data(), desc.max_bytes, sequence, (sequence - 1) * 256. / 48000) != REAWEB_OK) return 2;
    }
    std::string command;
    if (!std::getline(std::cin, command) || command != "close") return 3;
  } else if (jitter || burst || pressure) {
    if (!publish(1)) return 2;
    std::string command;
    while (std::getline(std::cin, command) && command != "close") {
      const auto first = static_cast<unsigned>(std::stoul(command));
      for (unsigned i = 0; i < (burst ? 3u : 1u); ++i) if (!publish(first + i)) return 2;
      std::cout << "published" << std::endl;
    }
  } else for (unsigned sequence = 1; sequence <= 120; ++sequence) {
    if (!publish(sequence)) return 2;
    std::this_thread::sleep_until(begin + std::chrono::microseconds(sequence * 16667));
  }
  if (probe && (probe->input->invalid || probe->input->received != published)) {
    std::cerr << "Unexpected native delivery during mixed 4K transport" << std::endl;
    return 4;
  }
  const double latency = hub.frame_ack_ms(handle);
  hub.close(handle);
  // Keep transport alive until the consumer has received the complete close.
  std::string done;
  if (!std::getline(std::cin, done) || done != "done") return 3;
  auto diagnostics = hub.info(); diagnostics["frameLatencyMs"] = latency;
  std::cout << diagnostics.dump() << std::endl;
}
