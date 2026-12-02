#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "media/hap_player.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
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

// Read-ahead: the worker decodes the wanted frame first, then the next kAhead
// frames in the direction of play, into a small cache. When the playhead
// reaches a frame it is usually decoded already, instead of one render late.
struct HapPlayer::State {
  static constexpr int kAhead = 4;  // ~67 ms of cushion at 60 fps against slow reads
  static constexpr size_t kMaxPinned = 5;  // start frame + up to 4 cue frames
  static constexpr size_t kSlots = kAhead + 1 + kMaxPinned;
  MovReader reader;
  HapInfo info;
  std::mutex m;  // guards everything below
  size_t wanted = 0, delivered = SIZE_MAX, lastRequest = SIZE_MAX;
  long step = 1;  // predicted direction of play (+1 / -1), from consecutive requests
  bool hasWanted = false, queued = false, busy = false;
  bool readAhead = true;  // off for thumbnails: decode only the wanted frame
  std::vector<size_t> pinned;  // preloaded frames (start, cues): never evicted or trimmed
  bool isPinned(size_t f) const { return std::find(pinned.begin(), pinned.end(), f) != pinned.end(); }
  struct Slot {
    size_t frame = SIZE_MAX;
    std::vector<uint8_t> data;
  };
  Slot cache[kSlots];

  size_t frames() const { return std::max<size_t>(1, info.frames); }
  size_t ahead(int k) const {  // wanted + k frames in the direction of play, wrapping
    const long n = static_cast<long>(frames());
    long f = (static_cast<long>(wanted) + k * step) % n;
    if (f < 0) f += n;
    return static_cast<size_t>(f);
  }
  // How far `f` is behind the wanted frame in the direction of play (0 = it is the wanted frame).
  size_t behind(size_t f) const {
    const long n = static_cast<long>(frames());
    long d = ((static_cast<long>(wanted) - static_cast<long>(f)) * step) % n;
    if (d < 0) d += n;
    return static_cast<size_t>(d);
  }
  bool cached(size_t f) const {
    if (f == delivered) return true;  // on screen: the renderer's buffer holds it
    for (auto& s : cache) if (s.frame == f) return true;
    return false;
  }
  // Next frame worth decoding: the wanted one, then read-ahead; SIZE_MAX if all are cached.
  size_t nextToDecode() const {
    if (!hasWanted) return SIZE_MAX;
    for (int k = 0; k <= (readAhead ? kAhead : 0); ++k)
      if (!cached(ahead(k))) return ahead(k);
    for (size_t f : pinned)  // then preloads (cue frames)
      if (f < frames() && !cached(f)) return f;
    return SIZE_MAX;
  }
  // Slot to overwrite: an empty one, else the frame furthest from the playhead's window.
  Slot& victim() {
    Slot* best = &cache[0];
    size_t bestScore = 0;
    for (auto& s : cache) {
      if (s.frame == SIZE_MAX) return s;
      if (isPinned(s.frame)) continue;  // preloaded frames stay
      size_t score = behind(s.frame);  // frames already passed score high (they are behind)
      for (int k = 0; k <= kAhead; ++k) if (s.frame == ahead(k)) score = 0;  // still useful
      if (score >= bestScore) { bestScore = score; best = &s; }
    }
    return *best;
  }
};

namespace {

// Decode statistics, summed over all workers (read and reset by takeDecodeStats).
std::atomic<uint64_t> gReadNs{0}, gDecodeNs{0}, gDecoded{0};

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
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);  // the render thread goes first
#endif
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
        if (s->busy) continue;
        frame = s->nextToDecode();
        if (frame == SIZE_MAX) continue;  // wanted and read-ahead frames are all cached
        s->busy = true;  // only one worker touches this player's reader at a time
      }
      const auto t0 = std::chrono::steady_clock::now();
      bool ok = s->reader.readFrame(frame, packet);
      const auto t1 = std::chrono::steady_clock::now();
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
      const auto t2 = std::chrono::steady_clock::now();
      gReadNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
      gDecodeNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(t2 - t1).count());
      ++gDecoded;
      bool again = false;
      {
        std::lock_guard lk(s->m);
        // A bad frame is cached as empty data, so it is skipped instead of retried forever.
        auto& slot = s->victim();
        slot.frame = frame;
        if (ok) slot.data.swap(out);
        else slot.data.clear();
        s->busy = false;
        if (!s->queued && s->nextToDecode() != SIZE_MAX) { s->queued = true; again = true; }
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

HapPlayer::DecodeStats HapPlayer::takeDecodeStats() {
  DecodeStats s;
  s.frames = gDecoded.exchange(0);
  const uint64_t r = gReadNs.exchange(0), d = gDecodeNs.exchange(0);
  if (s.frames) {
    s.readMs = static_cast<double>(r) / 1e6 / static_cast<double>(s.frames);
    s.decodeMs = static_cast<double>(d) / 1e6 / static_cast<double>(s.frames);
  }
  return s;
}

void HapPlayer::trim() {
  State& s = *state_;
  std::lock_guard lk(s.m);
  for (auto& slot : s.cache) {
    if (slot.frame != SIZE_MAX && s.isPinned(slot.frame)) continue;  // keep preloaded frames
    slot.frame = SIZE_MAX;
    std::vector<uint8_t>().swap(slot.data);  // release the memory, not just the size
  }
  s.hasWanted = false;
  s.lastRequest = SIZE_MAX;
}

void HapPlayer::prime(const std::vector<size_t>& frames) {
  if (frames.empty()) return;
  {
    State& s = *state_;
    std::lock_guard lk(s.m);
    std::vector<size_t> want(frames.begin(), frames.begin() + static_cast<std::ptrdiff_t>(std::min(frames.size(), State::kMaxPinned)));
    bool all = want == s.pinned;
    for (size_t f : want) all = all && s.cached(f);
    if (all) return;  // nothing to do (the common case, every frame)
    s.pinned = std::move(want);
  }
  request(frames.front(), false);  // the start frame first; cue frames follow (nextToDecode)
}

void HapPlayer::request(size_t frame, bool readAhead) {
  bool push = false;
  {
    State& s = *state_;
    std::lock_guard lk(s.m);
    const bool aheadChanged = s.readAhead != readAhead;
    s.readAhead = readAhead;
    if (s.hasWanted && s.wanted == frame && !aheadChanged) return;
    // Direction of play from consecutive requests (small steps only: a jump says nothing).
    if (s.lastRequest != SIZE_MAX) {
      const long n = static_cast<long>(s.frames());
      long d = static_cast<long>(frame) - static_cast<long>(s.lastRequest);
      if (d > n / 2) d -= n;  // wrapped around a loop
      if (d < -n / 2) d += n;
      if (d != 0 && std::labs(d) <= 4) s.step = d > 0 ? 1 : -1;
    }
    s.lastRequest = frame;
    s.wanted = frame;
    s.hasWanted = true;
    if (!s.queued && !s.busy && s.nextToDecode() != SIZE_MAX) { s.queued = true; push = true; }
  }
  if (push) DecodePool::get().push(state_);
}

bool HapPlayer::takeReady(std::vector<uint8_t>& dxt, size_t& frame) {
  State& s = *state_;
  std::lock_guard lk(s.m);
  // Best cached frame: the wanted one, else the closest one behind it (never one ahead).
  State::Slot* best = nullptr;
  for (auto& slot : s.cache) {
    if (slot.frame == SIZE_MAX || slot.data.empty()) continue;
    if (s.behind(slot.frame) > s.frames() / 2) continue;  // that is ahead of the playhead
    if (!best || s.behind(slot.frame) < s.behind(best->frame)) best = &slot;
  }
  if (!best || best->frame == s.delivered) return false;
  // A stand-in for a frame not decoded yet must be close: never a far-away preloaded cue frame.
  if (s.behind(best->frame) > 8) return false;
  if (s.delivered != SIZE_MAX && s.behind(s.delivered) <= s.frames() / 2 && s.behind(best->frame) >= s.behind(s.delivered))
    return false;  // what is on screen is already as close
  // No copy: the caller's buffer holds the frame it showed before (it only ever comes from
  // here), so swapping and relabelling the slot keeps the cache exact.
  const size_t previous = s.delivered;
  frame = s.delivered = best->frame;
  dxt.swap(best->data);
  best->frame = best->data.empty() ? SIZE_MAX : previous;
  return true;
}

}  // namespace palantir::media
