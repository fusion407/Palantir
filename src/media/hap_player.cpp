#include "media/hap_player.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

extern "C" {
#include "hap.h"
}

namespace palantir::media {
namespace {

constexpr unsigned kGL_DXT1 = 0x83F0;   // GL_COMPRESSED_RGB_S3TC_DXT1_EXT
constexpr unsigned kGL_DXT5 = 0x83F3;   // GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
constexpr unsigned kGL_BC7 = 0x8E8C;    // GL_COMPRESSED_RGBA_BPTC_UNORM
constexpr unsigned kGL_RGTC1 = 0x8DBB;  // GL_COMPRESSED_RED_RGTC1

bool fillInfo(const MovVideoTrack& t, HapInfo& info, std::string& error) {
  info.codec = t.codec;
  info.width = t.width;
  info.height = t.height;
  info.fps = t.fps > 0 ? t.fps : 30;
  info.frames = t.frameCount();
  const size_t blocks = size_t((t.width + 3) / 4) * size_t((t.height + 3) / 4);
  if (t.codec == "Hap1") { info.kind = HapKind::DXT1; info.glFormat = kGL_DXT1; info.bytesPerFrame = blocks * 8; }
  else if (t.codec == "Hap5") { info.kind = HapKind::DXT5; info.glFormat = kGL_DXT5; info.bytesPerFrame = blocks * 16; }
  else if (t.codec == "HapY") { info.kind = HapKind::YCoCgDXT5; info.glFormat = kGL_DXT5; info.bytesPerFrame = blocks * 16; }
  else if (t.codec == "HapM") {
    info.kind = HapKind::YCoCgAlpha;
    info.glFormat = kGL_DXT5;
    info.bytesPerFrame = blocks * 16;
    info.alphaGlFormat = kGL_RGTC1;
    info.alphaBytes = blocks * 8;
  }
  else if (t.codec == "Hap7") { info.kind = HapKind::BC7; info.glFormat = kGL_BC7; info.bytesPerFrame = blocks * 16; }
  else {
    error = "codec '" + t.codec + "' is not supported (Hap, Hap Alpha, Hap Q, Hap Q Alpha and Hap R are)";
    return false;
  }
  if (t.width <= 0 || t.height <= 0) { error = "invalid frame size"; return false; }
  return true;
}

void serialCallback(HapDecodeWorkFunction fn, void* p, unsigned int count, void*) {
  for (unsigned int i = 0; i < count; ++i) fn(p, i);
}

}  // namespace

struct HapPlayer::State {
  MovReader reader;
  HapInfo info;
  std::mutex m;
  size_t wanted = 0, decoded = SIZE_MAX, delivered = SIZE_MAX;
  bool hasWanted = false, queued = false, busy = false;
  std::vector<uint8_t> ready;  // last decoded frame (guarded by m)
};

namespace {

// Process-wide pool of decode workers. Jobs hold weak references, so a player
// can be destroyed while one of its frames is queued.
class DecodePool {
 public:
  static DecodePool& get() {
    static DecodePool pool;
    return pool;
  }
  size_t threads() const { return workers_.size(); }

  void push(std::weak_ptr<HapPlayer::State> s) {
    {
      std::lock_guard lk(m_);
      jobs_.push_back(std::move(s));
    }
    cv_.notify_one();
  }

  ~DecodePool() {
    {
      std::lock_guard lk(m_);
      quit_ = true;
    }
    cv_.notify_all();
    for (auto& t : workers_) t.join();
  }

 private:
  DecodePool() {
    const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    const unsigned n = std::clamp(hw / 2, 2u, 8u);
    for (unsigned i = 0; i < n; ++i) workers_.emplace_back([this] { run(); });
  }

  void run() {
    std::vector<uint8_t> packet, out;
    for (;;) {
      std::shared_ptr<HapPlayer::State> s;
      {
        std::unique_lock lk(m_);
        cv_.wait(lk, [&] { return quit_ || !jobs_.empty(); });
        if (quit_) return;
        s = jobs_.front().lock();
        jobs_.pop_front();
      }
      if (!s) continue;  // player was destroyed
      size_t frame;
      {
        std::lock_guard lk(s->m);
        s->queued = false;
        if (s->busy || !s->hasWanted || s->wanted == s->decoded) continue;
        s->busy = true;  // only one worker touches this player's reader at a time
        frame = s->wanted;
      }
      bool ok = s->reader.readFrame(frame, packet);
      out.resize(s->info.bytesPerFrame + s->info.alphaBytes);
      if (ok) {
        unsigned long used = 0;
        unsigned int fmt = 0;
        ok = HapDecode(packet.data(), static_cast<unsigned long>(packet.size()), 0, serialCallback, nullptr, out.data(),
                       static_cast<unsigned long>(s->info.bytesPerFrame), &used, &fmt) == HapResult_No_Error;
        if (ok && s->info.alphaBytes)
          ok = HapDecode(packet.data(), static_cast<unsigned long>(packet.size()), 1, serialCallback, nullptr,
                         out.data() + s->info.bytesPerFrame, static_cast<unsigned long>(s->info.alphaBytes), &used,
                         &fmt) == HapResult_No_Error;
      }
      bool again = false;
      {
        std::lock_guard lk(s->m);
        if (ok) s->ready.swap(out);
        s->decoded = frame;  // a bad frame is skipped instead of retried forever
        s->busy = false;
        if (s->hasWanted && s->wanted != s->decoded && !s->queued) { s->queued = true; again = true; }
      }
      if (again) push(s);
    }
  }

  std::mutex m_;
  std::condition_variable cv_;
  std::deque<std::weak_ptr<HapPlayer::State>> jobs_;
  std::vector<std::thread> workers_;
  bool quit_ = false;
};

}  // namespace

bool probeHap(const std::filesystem::path& path, HapInfo& info, std::string& error) {
  MovReader r;
  if (!r.open(path, error)) return false;
  return fillInfo(r.track(), info, error);
}

HapPlayer::HapPlayer() : state_(std::make_shared<State>()) {}
HapPlayer::~HapPlayer() = default;  // queued jobs hold weak references; an in-flight decode keeps State alive

bool HapPlayer::open(const std::filesystem::path& path, std::string& error) {
  if (!state_->reader.open(path, error)) return false;
  return fillInfo(state_->reader.track(), state_->info, error);
}

const HapInfo& HapPlayer::info() const { return state_->info; }

size_t HapPlayer::poolThreads() { return DecodePool::get().threads(); }

void HapPlayer::request(size_t frame) {
  bool push = false;
  {
    std::lock_guard lk(state_->m);
    if (state_->hasWanted && state_->wanted == frame) return;
    state_->wanted = frame;
    state_->hasWanted = true;
    if (!state_->queued && !state_->busy && state_->decoded != frame) { state_->queued = true; push = true; }
  }
  if (push) DecodePool::get().push(state_);
}

bool HapPlayer::takeReady(std::vector<uint8_t>& dxt, size_t& frame) {
  std::lock_guard lk(state_->m);
  if (state_->decoded == SIZE_MAX || state_->decoded == state_->delivered || state_->ready.empty()) return false;
  dxt.swap(state_->ready);  // caller's previous buffer becomes the next scratch
  frame = state_->delivered = state_->decoded;
  return true;
}

}  // namespace palantir::media
