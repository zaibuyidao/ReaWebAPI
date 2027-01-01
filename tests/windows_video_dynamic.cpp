#include "../src/platform/windows/win_video_presenter.cpp"
#include <iostream>
#include <stdexcept>
#include <fstream>
#include <cmath>

using namespace reaweb;
#define CHECK(value) do { if (!(value)) throw std::runtime_error(std::string("Check failed at ") + std::to_string(__LINE__) + ": " #value); } while (false)

void wait_gpu(Worker& worker, Slot& slot) {
  worker.context->End(slot.completion.Get());
  worker.context->Flush();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (worker.context->GetData(slot.completion.Get(), nullptr, 0, 0) != S_OK) {
    CHECK(std::chrono::steady_clock::now() < deadline);
    Sleep(1);
  }
}

void verify_upload(Worker& worker, Slot& slot, unsigned char value) {
  if (!slot.shader_uploaded) worker.upload_shader(slot);
  for (int plane = 0; plane < (worker.i420 ? 3 : 1); ++plane) {
    D3D11_TEXTURE2D_DESC desc{};
    slot.textures[plane]->GetDesc(&desc);
    const UINT w = plane ? slot.width / 2 : slot.width, h = plane ? slot.height / 2 : slot.height;
    CHECK(worker.i420 ? desc.Width == w && desc.Height == h : desc.Width >= w && desc.Height >= h);
    desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;
    require(worker.device->CreateTexture2D(&desc, nullptr, &readback), "Cannot allocate test readback");
    worker.context->CopyResource(readback.Get(), slot.textures[plane].Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    require(worker.context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Cannot read test video texture");
    const size_t row_bytes = size_t(w) * (worker.i420 ? 1 : 4);
    const auto* pixels = static_cast<const unsigned char*>(mapped.pData);
    bool equal = true;
    for (unsigned y = 0; y < h; ++y)
      for (size_t x = 0; x < row_bytes; ++x) equal &= pixels[size_t(y) * mapped.RowPitch + x] == value;
    worker.context->Unmap(readback.Get(), 0);
    CHECK(equal);
  }
}

void check_format(HWND window, bool i420) {
  auto host = std::make_shared<CompositionHost>(window);
  Worker worker(1280, 720, i420); worker.initialize();
  Surface surface; surface.composition = host->composition;
  require(host->composition->CreateVisual(&surface.visual), "Cannot create test visual");
  host->attach(surface.visual.Get());
  surface.layout.width = 320; surface.layout.height = 240;
  surface.layout.content_width = 320; surface.layout.content_height = 240; surface.layout.visible = true;
  const auto* device = worker.device.Get();
  ComPtr<IDXGISwapChain1> chain;
  ComPtr<ID3D11RenderTargetView> target;
  auto& slot = worker.slots[0];
  ComPtr<ID3D11Texture2D> large;
  uint64_t sequence = 0;
  for (const auto size : {std::pair{1280u, 720u}, {1920u, 1080u}, {3840u, 2160u}, {640u, 480u}, {480u, 640u}, {1576u, 1272u}, {808u, 1272u}, {744u, 1288u}, {18u, 6u}, {2u, 2u}, {1280u, 720u}, {3840u, 2160u}}) {
    slot.width = size.first; slot.height = size.second;
    slot.sequence = ++sequence; slot.epoch = worker.epoch;
    const auto value = static_cast<unsigned char>(40 + sequence);
    auto pixels = std::make_shared<const std::vector<unsigned char>>(size_t(slot.width) * slot.height * (i420 ? 3 : 8) / 2, value);
    std::weak_ptr<const std::vector<unsigned char>> lifetime = pixels;
    slot.stage({pixels->data(), pixels->size(), sequence, 0, false, slot.width, slot.height,
                slot.width * (i420 ? 1u : 4u), 0, pixels}, !i420);
    pixels.reset();
    CHECK(lifetime.expired() == i420);
    CHECK(slot.bytes.empty() == !i420);
    worker.upload(slot);
    CHECK(lifetime.expired());
    verify_upload(worker, slot, value);
    if (!i420) {
      if (!large && slot.width == 3840) large = slot.textures[0];
      if (large) CHECK(slot.textures[0].Get() == large.Get());
    }
    if(sequence>1){surface.retry_sequence=sequence-1;surface.retry_epoch=slot.epoch;}
    const auto dropped=surface.dropped;
    // This hidden test surface does not receive desktop frame pacing signals.
    surface.frame_permitted = true;
    CHECK(worker.draw(surface, slot, true));
    if(sequence>1){CHECK(surface.retry_sequence!=sequence-1);CHECK(surface.dropped==dropped+1);}
    wait_gpu(worker, slot);
    if (!chain) chain = surface.chain;
    DXGI_SWAP_CHAIN_DESC1 swap_desc{};
    CHECK(SUCCEEDED(surface.chain->GetDesc1(&swap_desc)));
    CHECK(swap_desc.AlphaMode == DXGI_ALPHA_MODE_IGNORE);
    CHECK(surface.back_buffer);
    if (!i420) {
      CHECK(surface.render_target);
      if (!target) target = surface.render_target;
      CHECK(surface.render_target.Get() == target.Get());
    }
    CHECK(chain.Get() == surface.chain.Get() && device == worker.device.Get());
    CHECK(!surface.failed && worker.dimensions == ((uint64_t(slot.width) << 32) | slot.height));
  }
  CHECK(worker.uploaded == sequence);
  worker.release_surface(surface);
  CHECK(!surface.back_buffer && !surface.render_target && !surface.video_output);
  worker.context->ClearState(); worker.context->Flush();
}

void check_submission(HWND window, bool i420) {
  Json desc={{"name","dynamic.video"},{"format","rgba8"},{"width",1280},{"height",720},{"stride",5120}};
  if(i420)desc.update({{"format","i420"},{"width",808},{"height",1272},{"stride",808},{"colorMatrix","bt709"},{"colorRange","limited"},{"colorConversion","reaper-sse"}});
  auto host=make_win_video_host(window);
  auto presenter=make_win_video_presenter(host,desc);
  auto source=std::static_pointer_cast<Source>(presenter->source());
  uint64_t sequence=0;
  for(const auto size:{std::pair{1576u,1272u},{808u,1272u},{744u,1288u},{3840u,2160u},{480u,640u},{1920u,1080u}}) {
    std::vector<unsigned char> pixels(size_t(size.first)*size.second*(i420?3:8)/2,51);
    const auto available = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::none_of(source->worker->slots.begin(), source->worker->slots.end(), [](const Slot& slot) { return slot.status == 0; })) {
      CHECK(std::chrono::steady_clock::now() < available); Sleep(1);
    }
    source->submit({pixels.data(),pixels.size(),++sequence,0,false,size.first,size.second,size.first*(i420?1u:4u)});
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(source->worker->uploaded<sequence&&!source->worker->failed) {
      if (std::chrono::steady_clock::now() >= deadline) {
        std::cerr << "Submission timeout i420=" << i420 << " sequence=" << sequence << " uploaded=" << source->worker->uploaded << " slots=";
        for (const auto& slot : source->worker->slots) std::cerr << slot.status << ',';
        std::cerr << '\n';
        CHECK(false);
      }
      Sleep(1);
    }
    CHECK(!presenter->closed());
    const auto diagnostics=presenter->diagnostics();
    CHECK(diagnostics["sourceWidth"]==size.first&&diagnostics["sourceHeight"]==size.second);
  }
  desc["width"]=1920;desc["height"]=1080;desc["stride"]=i420?1920:7680;
  auto late=make_win_video_presenter(host,desc);
  CHECK(late->source()==source&&!late->closed());
  late->invalidate();presenter->invalidate();
}


void check_i420_pixels(const fs::path& directory = {}) {
  Worker worker(2, 2, true); worker.initialize();
  size_t files = 0, checked = 0; int maximum_error = 0;
  std::vector<fs::path> fixtures{fs::path{}};
  if (!directory.empty()) for (const auto& entry : fs::directory_iterator(directory))
    if (entry.path().extension() == ".i420") fixtures.push_back(entry.path());
  for (const auto& fixture : fixtures) {
    auto& slot = worker.slots[0];
    if (fixture.empty()) {
      slot.width = 18; slot.height = 12;
      slot.bytes.resize(size_t(slot.width) * slot.height * 3 / 2);
      for (size_t i = 0; i < slot.bytes.size(); ++i) slot.bytes[i] = static_cast<unsigned char>(16 + (i * 73 + i / 7) % 220);
    } else {
      std::ifstream input(fixture, std::ios::binary);
      uint32_t size[2]{}; input.read(reinterpret_cast<char*>(size), sizeof(size));
      slot.width = size[0]; slot.height = size[1];
      CHECK(slot.width && slot.height && !(slot.width & 1) && !(slot.height & 1) && slot.width <= 8192 && slot.height <= 8192);
      slot.bytes.resize(size_t(slot.width) * slot.height * 3 / 2);
      input.read(reinterpret_cast<char*>(slot.bytes.data()), slot.bytes.size()); CHECK(input.good());
    }
    const auto w = slot.width, h = slot.height;
    worker.upload(slot); worker.upload_shader(slot);
    for (const double divisor : {0.5, 1., 1.5, 3., 4.7}) {
      if (divisor != 1 && !fixture.empty()) continue;
      const auto ow = (std::max)(1u, unsigned(w / divisor)), oh = (std::max)(1u, unsigned(h / divisor));
      D3D11_TEXTURE2D_DESC desc{}; desc.Width = ow; desc.Height = oh; desc.MipLevels = desc.ArraySize = 1;
      desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1; desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      ComPtr<ID3D11Texture2D> output, readback; ComPtr<ID3D11RenderTargetView> target;
      require(worker.device->CreateTexture2D(&desc, nullptr, &output), "Cannot create color test output");
      require(worker.device->CreateRenderTargetView(output.Get(), nullptr, &target), "Cannot create color test target");
      D3D11_VIEWPORT viewport{0, 0, float(ow), float(oh), 0, 1}; auto* context = worker.context.Get();
      context->RSSetViewports(1, &viewport); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->VSSetShader(worker.vertex.Get(), nullptr, 0); context->PSSetShader(worker.pixel.Get(), nullptr, 0);
      float values[8]{float(ow), float(oh), 0, 0, 0, 0, float(w), float(h)};
      context->UpdateSubresource(worker.constants.Get(), 0, nullptr, values, 0, 0);
      auto* constants = worker.constants.Get(); context->PSSetConstantBuffers(0, 1, &constants);
      auto* sampler = worker.sampler.Get(); context->PSSetSamplers(0, 1, &sampler);
      ID3D11ShaderResourceView* views[]{slot.views[0].Get(), slot.views[1].Get(), slot.views[2].Get()}; context->PSSetShaderResources(0, 3, views);
      auto* view = target.Get(); context->OMSetRenderTargets(1, &view, nullptr); context->Draw(3, 0);
      ID3D11ShaderResourceView* empty[3]{}; context->PSSetShaderResources(0, 3, empty); context->OMSetRenderTargets(0, nullptr, nullptr);
      desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      require(worker.device->CreateTexture2D(&desc, nullptr, &readback), "Cannot create color test readback");
      context->CopyResource(readback.Get(), output.Get()); D3D11_MAPPED_SUBRESOURCE mapped{};
      require(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Cannot map color test output");
      const auto sample = [&](size_t plane, unsigned pw, unsigned ph, unsigned x, unsigned y) {
        const double rx = (std::max)(1., double(pw) / ow), ry = (std::max)(1., double(ph) / oh);
        if (rx > 1 || ry > 1) {
          const double cx = (x + .5) * pw / ow, cy = (y + .5) * ph / oh;
          const double left = cx - rx / 2, right = cx + rx / 2, top = cy - ry / 2, bottom = cy + ry / 2;
          double sum = 0;
          for (int py = int(std::floor(top)); py < int(std::ceil(bottom)); ++py)
            for (int px = int(std::floor(left)); px < int(std::ceil(right)); ++px) {
              const double weight = ((std::min)(right, px + 1.) - (std::max)(left, double(px))) *
                                    ((std::min)(bottom, py + 1.) - (std::max)(top, double(py)));
              sum += weight * slot.bytes[plane + size_t(std::clamp(py, 0, int(ph) - 1)) * pw + std::clamp(px, 0, int(pw) - 1)];
            }
          return sum / (rx * ry);
        }
        const double sx = (x + .5) * pw / ow - .5, sy = (y + .5) * ph / oh - .5;
        const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy)); const double fx = sx - x0, fy = sy - y0;
        const auto at = [&](int px, int py) { return slot.bytes[plane + size_t(std::clamp(py, 0, int(ph) - 1)) * pw + std::clamp(px, 0, int(pw) - 1)]; };
        return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) +
               (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
      };
      for (unsigned y = 0; y < oh; ++y) for (unsigned x = 0; x < ow; ++x) {
        if (!fixture.empty() && x && y && x + 1 != ow && y + 1 != oh && (x % 31 || y % 29)) continue;
        const double yy = (sample(0, w, h, x, y) - 16.) / 219.;
        const double u = (sample(size_t(w) * h, w / 2, h / 2, x, y) - 128) / 224.;
        const double v = (sample(size_t(w) * h * 5 / 4, w / 2, h / 2, x, y) - 128) / 224.;
        const double expected[]{yy + u * 1.8556, yy - u * .187324273 - v * .468124273, yy + v * 1.5748};
        const auto* pixel = static_cast<const unsigned char*>(mapped.pData) + size_t(y) * mapped.RowPitch + x * 4;
        for (int c = 0; c < 3; ++c) maximum_error = (std::max)(maximum_error, std::abs(int(pixel[c]) - int(std::lround(std::clamp(expected[c], 0., 1.) * 255))));
        CHECK(pixel[3] == 255); ++checked;
      }
      context->Unmap(readback.Get(), 0); CHECK(maximum_error <= 1);
    }
    ++files;
  }
  CHECK(directory.empty() || files > 1); std::cout << "I420 fixtures=" << files << " border/interior pixels=" << checked << " max RGB error=" << maximum_error << "\n";
}

void check_video_processor() {
  Worker worker(3840, 2160, true); worker.initialize();
  Surface surface; auto& slot = worker.slots[0]; slot.width = 3840; slot.height = 2160;
  const size_t count = size_t(slot.width) * slot.height;
  slot.bytes.assign(count * 3 / 2, 128);
  for (size_t y = 0; y < slot.height; ++y) for (size_t x = 0; x < slot.width; ++x)
    slot.bytes[y * slot.width + x] = ((x + y) & 1) ? 235 : 16;
  worker.upload(slot);
  unsigned tested = 0;
  for (const auto size : {std::pair{624, 351}, {1001, 563}, {2560, 1440}, {127, 71}, {17, 11}}) {
    surface.width = size.first; surface.height = size.second;
    D3D11_TEXTURE2D_DESC desc{}; desc.Width = size.first; desc.Height = size.second;
    desc.MipLevels = desc.ArraySize = 1; desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> output, readback;
    require(worker.device->CreateTexture2D(&desc, nullptr, &output), "Cannot create video processor test output");
    if (!worker.draw_video(surface, slot, output.Get(), {0, 0, 1, 1})) {
      std::cout << "Video processor unsupported for " << size.first << "x" << size.second << ", shader fallback retained\n";
      continue;
    }
    CHECK(slot.video_uploaded && !slot.shader_uploaded);
    auto input_view = slot.video_input;
    auto output_view = surface.video_output;
    CHECK(input_view && output_view);
    CHECK(worker.draw_video(surface, slot, output.Get(), {0, 0, 1, 1}));
    CHECK(slot.video_input.Get() == input_view.Get() && surface.video_output.Get() == output_view.Get());
    ComPtr<ID3D11Texture2D> replacement;
    require(worker.device->CreateTexture2D(&desc, nullptr, &replacement), "Cannot create replacement output");
    CHECK(worker.draw_video(surface, slot, replacement.Get(), {0, 0, 1, 1}));
    CHECK(slot.video_input.Get() == input_view.Get() && surface.video_output.Get() != output_view.Get());
    CHECK(surface.back_buffer.Get() == replacement.Get());
    desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    require(worker.device->CreateTexture2D(&desc, nullptr, &readback), "Cannot create video processor readback");
    worker.context->CopyResource(readback.Get(), output.Get()); D3D11_MAPPED_SUBRESOURCE mapped{};
    require(worker.context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Cannot map video processor output");
    double error = 0; size_t pixels = 0;
    for (int y = 2; y < size.second - 2; ++y) for (int x = 2; x < size.first - 2; ++x) {
      const auto* pixel = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch + x * 4;
      for (int c = 0; c < 3; ++c) error += std::abs(pixel[c] - 127.5);
      CHECK(pixel[3] == 255); ++pixels;
    }
    worker.context->Unmap(readback.Get(), 0);
    CHECK(error / (pixels * 3) < 3); ++tested;
  }
  std::cout << "System video processor scaling cases=" << tested << "\n";
  if (tested) {
    std::fill(slot.bytes.begin(), slot.bytes.begin() + count, 100);
    std::fill(slot.bytes.begin() + count, slot.bytes.begin() + count * 5 / 4, 90);
    std::fill(slot.bytes.begin() + count * 5 / 4, slot.bytes.end(), 180);
    worker.upload(slot); surface.width = 640; surface.height = 480;
    D3D11_TEXTURE2D_DESC desc{}; desc.Width = 640; desc.Height = 480;
    desc.MipLevels = desc.ArraySize = 1; desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> output, readback;
    require(worker.device->CreateTexture2D(&desc, nullptr, &output), "Cannot create video letterbox test");
    if (worker.draw_video(surface, slot, output.Get(), {0, -1.f/6, 1, 4.f/3})) {
      desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      require(worker.device->CreateTexture2D(&desc, nullptr, &readback), "Cannot create letterbox readback");
      worker.context->CopyResource(readback.Get(), output.Get()); D3D11_MAPPED_SUBRESOURCE mapped{};
      require(worker.context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Cannot map letterbox output");
      const auto* black = static_cast<const unsigned char*>(mapped.pData) + mapped.RowPitch;
      CHECK(black[0] == 0 && black[1] == 0 && black[2] == 0 && black[3] == 255);
      const auto* color = static_cast<const unsigned char*>(mapped.pData) + 240 * mapped.RowPitch + 320 * 4;
      const double y = 84. / 219, u = -38. / 224, v = 52. / 224;
      const double expected[]{y + u * 1.8556, y - u * .187324273 - v * .468124273, y + v * 1.5748};
      for (int c = 0; c < 3; ++c) CHECK(std::abs(int(color[c]) - int(std::lround(expected[c] * 255))) <= 2);
      CHECK(color[3] == 255); worker.context->Unmap(readback.Get(), 0);
    }
  }
}

void check_slot_retirement() {
  Worker worker(16, 16, false);
  auto& retired = worker.slots[0];
  retired.status = 3;
  retired.retire();
  // Prefer an idle texture, but accept a CPU copy even if the last
  // remaining GPU slot is still in use.
  auto* a = worker.reserve(1, 1);
  auto* b = worker.reserve(1, 1);
  CHECK(a && b && a != b && a != &retired && b != &retired);
  CHECK(worker.reserve(1, 1) == &retired);
  CHECK(!worker.reserve(1, 1));
  auto publish = [](Slot& s, uint64_t sequence) {
    s.sequence = sequence; s.epoch = 1; s.timeline = 1; s.status = 2;
  };
  publish(retired, 41);
  publish(*a, 42);
  bool waiting = false;
  CHECK(!worker.take_next(waiting) && waiting);
  CHECK(retired.status == 2 && a->status == 2);
  retired.gpu_pending = false;
  CHECK(worker.take_next(waiting) == &retired && !waiting);
  CHECK(worker.take_next(waiting) == a && !waiting);
  retired.retire();
  CHECK(worker.reserve(1, 1) == &retired);
  auto pixels = std::make_shared<const std::vector<unsigned char>>(16 * 16 * 4, 67);
  std::weak_ptr<const std::vector<unsigned char>> lifetime = pixels;
  retired.stage({pixels->data(), pixels->size(), 43, 0, false, 16, 16, 64, 1, pixels}, true);
  pixels.reset();
  CHECK(!lifetime.expired() && retired.bytes.empty());
  publish(retired, 43);
  CHECK(!worker.take_next(waiting) && waiting);
  // Changing timelines evicts only the pending CPU copy. The GPU fence
  // must remain in force for the replacement.
  CHECK(worker.reserve(2, 1) == &retired && retired.gpu_pending);
  CHECK(lifetime.expired() && !retired.storage);
  std::vector<unsigned char> borrowed(16 * 16 * 4, 97);
  auto other = std::make_shared<const std::vector<unsigned char>>(borrowed.size(), 1);
  retired.stage({borrowed.data(), borrowed.size(), 44, 0, false, 16, 16, 64, 2, other}, true);
  CHECK(!retired.storage && retired.bytes == borrowed);
  retired.timeline = 2; retired.sequence = 44; retired.status = 2;
  CHECK(!worker.take_next(waiting) && waiting);
  retired.gpu_pending = false;
  CHECK(worker.take_next(waiting) == &retired && retired.sequence == 44);
}

void check_rgba_shrink() {
  Worker worker(8, 8, false); worker.initialize();
  auto& slot = worker.slots[0];
  slot.width = slot.height = 8;
  slot.bytes.assign(8 * 8 * 4, 205);
  worker.upload(slot);
  auto texture = slot.textures[0];
  wait_gpu(worker, slot);
  slot.width = 3; slot.height = 2;
  slot.bytes.assign(3 * 2 * 4, 71);
  worker.upload(slot);
  CHECK(texture.Get() == slot.textures[0].Get());

  // Enlarge the 3x2 active frame by 2x with black on every edge. Sampling
  // the unused 8x8 texture area would leak the old bright pixels.
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = 10; desc.Height = 8; desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.BindFlags = D3D11_BIND_RENDER_TARGET;
  ComPtr<ID3D11Texture2D> output, readback;
  ComPtr<ID3D11RenderTargetView> target;
  require(worker.device->CreateTexture2D(&desc, nullptr, &output), "Cannot allocate RGBA output");
  require(worker.device->CreateRenderTargetView(output.Get(), nullptr, &target), "Cannot create RGBA target");
  auto* context = worker.context.Get();
  D3D11_VIEWPORT viewport{0, 0, 10, 8, 0, 1};
  context->RSSetViewports(1, &viewport);
  context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  context->VSSetShader(worker.vertex.Get(), nullptr, 0);
  context->PSSetShader(worker.pixel.Get(), nullptr, 0);
  float settings[]{10, 8, 3, 2, -1, -1, 5, 4};
  context->UpdateSubresource(worker.constants.Get(), 0, nullptr, settings, 0, 0);
  context->PSSetConstantBuffers(0, 1, worker.constants.GetAddressOf());
  context->PSSetShaderResources(0, 1, slot.views[0].GetAddressOf());
  context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
  context->Draw(3, 0);
  context->ClearState();
  desc.BindFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  require(worker.device->CreateTexture2D(&desc, nullptr, &readback), "Cannot allocate RGBA readback");
  context->CopyResource(readback.Get(), output.Get());
  D3D11_MAPPED_SUBRESOURCE mapped{};
  require(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Cannot read RGBA output");
  bool match = true;
  for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 10; ++x) {
    auto* pixel = static_cast<const unsigned char*>(mapped.pData) + y * mapped.RowPitch + x * 4;
    const int expected = x >= 2 && x < 8 && y >= 2 && y < 6 ? 71 : 0;
    match &= pixel[0] == expected && pixel[1] == expected && pixel[2] == expected && pixel[3] == 255;
  }
  context->Unmap(readback.Get(), 0);
  CHECK(match);
}

void check_dxgi_sampling() {
  DxgiSampling sampler;
  // Wrap, skip a poll, then ignore duplicate and stale QPC timestamps.
  sampler.sample(UINT_MAX-2, 1000, 1000);
  sampler.sample(UINT_MAX-1, 1016, 1000);
  sampler.sample(0, 1048, 1000);
  sampler.sample(0, 1048, 1000);
  sampler.sample(UINT_MAX, 1032, 1000);
  CHECK(sampler.intervals == 2);
  sampler.sample(1, 1064, 1000);
  CHECK(sampler.intervals == 3 && sampler.period_ms == 16);

  DXGI_FRAME_STATISTICS_MEDIA media{};
  const auto now = PresentationClock::time_point{} + std::chrono::seconds(1);
  media.PresentCount = UINT_MAX;
  media.SyncRefreshCount = 1;
  CHECK(sampler.confirm(0, media, now)); // No previous agreement.
  sampler.agreed_id = media.PresentCount;
  sampler.agreed_sync = media.SyncRefreshCount;
  sampler.agreement = now;
  CHECK(!sampler.confirm(0, media, now + std::chrono::milliseconds(3)));
  CHECK(sampler.confirm(0, media, now + std::chrono::milliseconds(4)));
  ++media.SyncRefreshCount;
  CHECK(sampler.confirm(0, media, now));
  media.PresentCount = 0;
  CHECK(!sampler.confirm(0, media, now)); // Already the oldest pending ID.
  media.PresentCount = 1;
  CHECK(sampler.confirm(0, media, now)); // Never suppress a jump.
  sampler.sample(2, 1072, 1000);
  CHECK(sampler.period_ms == 8 && sampler.intervals == 1);
  sampler.sample(80, 1584, 1000);
  CHECK(!sampler.period_ms && !sampler.intervals);

  CHECK(!sampler.consecutive(UINT_MAX-1, UINT_MAX, 0));
  CHECK(sampler.consecutive(1, 0, 2)); // Both counters wrapped.
  CHECK(!sampler.consecutive(3, 2, 1)); // Two refreshes elapsed.
  CHECK(!sampler.consecutive(8, 3, 1)); // Gap in the tracked queue.
}

void check_observations() {
  Worker worker(2, 2, false);
  worker.qpc_frequency = 1000;
  Surface surface;
  auto& q = surface.pending;
  q.push_back({UINT_MAX, 1, 1, false});
  q.push_back({0, 2, 1, false});
  q.push_back({1, 3, 1, false});
  worker.record(surface, {0, 110, 22}, {UINT_MAX, 100, 21});
  CHECK(surface.presented == 2 && surface.unobserved == 0 && surface.pending_count == 1);
  CHECK(surface.first_presented == 0.1 && surface.last_presented == 0.11);
  worker.record(surface, {0, 120}, {UINT_MAX, 130});
  CHECK(surface.presented == 2 && surface.pending_count == 1);
  q.push_back({2, 4, 1, false});
  worker.record(surface, {2, 160, 23}, {2, 160, 23});
  CHECK(surface.single_refresh_skips == 1);
  CHECK(surface.presented == 3 && surface.unobserved == 1 && surface.pending_count == 0);
  q.push_back({3, 4, 1, false});
  q.push_back({4, 5, 1, true});
  worker.record(surface, {3, 170}, {4, 180});
  CHECK(surface.presented == 3 && q.empty());
  q.push_back({5, 6, 1, false});
  ++worker.epoch;
  worker.record(surface, {5, 200}, {5, 200});
  CHECK(surface.presented == 3 && q.empty());
  surface.reset_pending();
  CHECK(!surface.sampling.have_flip && surface.single_refresh_skips == 1);
}

int main(int argc, char** argv) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const auto window = CreateWindowExW(0, L"STATIC", L"Dynamic video test", WS_OVERLAPPEDWINDOW,
    0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  try {
    CHECK(window);
    check_slot_retirement();
    check_rgba_shrink();
    check_dxgi_sampling();
    check_observations();
    check_format(window, false); check_format(window, true); check_submission(window, false); check_submission(window, true);
    check_i420_pixels(argc == 2 ? fs::u8path(argv[1]) : fs::path{});
    check_video_processor();
    DestroyWindow(window); CoUninitialize();
    std::cout << "D3D11 dynamic uploads, retained device/swapchain and late consumer sharing passed\n";
    return 0;
  } catch (const std::exception& error) {
    if (window) DestroyWindow(window);
    CoUninitialize(); std::cerr << error.what() << '\n'; return 1;
  }
}
