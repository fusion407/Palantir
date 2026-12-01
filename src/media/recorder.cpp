#include "media/recorder.h"

#include <algorithm>
#include <cstring>

#include "stb_dxt.h"

extern "C" {
#include "hap.h"
}

namespace palantir::media {

std::vector<uint8_t> Recorder::encodeHap1(const uint8_t* rgba, int w, int h) {
  const int bw = (w + 3) / 4, bh = (h + 3) / 4;
  std::vector<uint8_t> tex(static_cast<size_t>(bw) * bh * 8);
  uint8_t block[64];
  for (int by = 0; by < bh; ++by) {
    for (int bx = 0; bx < bw; ++bx) {
      for (int py = 0; py < 4; ++py) {
        // Hap stores the top row first; GL readback is bottom-up.
        const int y = std::min(by * 4 + py, h - 1);
        const uint8_t* row = rgba + static_cast<size_t>(h - 1 - y) * w * 4;
        for (int px = 0; px < 4; ++px) {
          const int x = std::min(bx * 4 + px, w - 1);
          std::memcpy(block + (py * 4 + px) * 4, row + x * 4, 4);
        }
      }
      stb_compress_dxt_block(tex.data() + (static_cast<size_t>(by) * bw + bx) * 8, block, 0, STB_DXT_NORMAL);
    }
  }
  unsigned long len = static_cast<unsigned long>(tex.size());
  unsigned int format = HapTextureFormat_RGB_DXT1, compressor = HapCompressorSnappy, chunks = 1;
  std::vector<uint8_t> out(HapMaxEncodedLength(1, &len, &format, &chunks));
  const void* in = tex.data();
  unsigned long used = 0;
  if (HapEncode(1, &in, &len, &format, &compressor, &chunks, out.data(), static_cast<unsigned long>(out.size()), &used) !=
      HapResult_No_Error)
    return {};
  out.resize(used);
  return out;
}

Recorder::~Recorder() { stop(); }

bool Recorder::start(const std::filesystem::path& path, int width, int height, int fps, std::string& error) {
  stop();
  std::error_code ec;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  if (!mov_.open(path, "Hap1", width, height, static_cast<uint32_t>(fps))) { error = "cannot write " + path.string(); return false; }
  path_ = path;
  w_ = width;
  h_ = height;
  fps_ = fps;
  startTime_ = -1;
  nextFrameTime_ = 0;
  nextIndex_ = nextToWrite_ = 0;
  written_ = dropped_ = 0;
  quit_ = false;
  inFlight_ = 0;
  const unsigned n = std::max(2u, std::thread::hardware_concurrency() > 2 ? std::thread::hardware_concurrency() - 2 : 2u);
  for (unsigned i = 0; i < n; ++i) workers_.emplace_back([this] { worker(); });
  running_ = true;
  return true;
}

void Recorder::push(std::vector<uint8_t>&& rgba, double now) {
  if (!running_) return;
  if (startTime_ < 0) startTime_ = now;
  // Next capture time on the fixed frame grid; skipped slots count as dropped.
  const uint64_t slot = static_cast<uint64_t>((now - startTime_) * fps_);
  nextFrameTime_ = startTime_ + static_cast<double>(slot + 1) / fps_;
  {
    std::lock_guard lk(m_);
    if (queue_.size() + inFlight_ >= workers_.size() * 2) {  // encoders saturated
      ++dropped_;
      return;
    }
    queue_.emplace_back(nextIndex_++, std::move(rgba));
  }
  cv_.notify_one();
}

void Recorder::worker() {
  for (;;) {
    std::pair<uint64_t, std::vector<uint8_t>> job;
    {
      std::unique_lock lk(m_);
      cv_.wait(lk, [&] { return quit_ || !queue_.empty(); });
      if (queue_.empty()) return;  // quit with nothing left
      job = std::move(queue_.front());
      queue_.pop_front();
      ++inFlight_;
    }
    std::vector<uint8_t> encoded = encodeHap1(job.second.data(), w_, h_);
    std::lock_guard lk(m_);
    --inFlight_;
    done_[job.first] = std::move(encoded);
    // Write whatever is now contiguous.
    for (auto it = done_.find(nextToWrite_); it != done_.end(); it = done_.find(nextToWrite_)) {
      if (!it->second.empty()) { mov_.addFrame(it->second.data(), it->second.size()); ++written_; }
      done_.erase(it);
      ++nextToWrite_;
    }
  }
}

bool Recorder::stop() {
  if (!running_ && workers_.empty()) return true;
  running_ = false;
  {
    std::lock_guard lk(m_);
    quit_ = true;
  }
  cv_.notify_all();
  for (auto& t : workers_) t.join();
  workers_.clear();
  queue_.clear();
  done_.clear();
  return mov_.finish();
}

}  // namespace palantir::media
