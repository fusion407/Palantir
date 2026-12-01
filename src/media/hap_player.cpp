#include "media/hap_player.h"

extern "C" {
#include "hap.h"
}

namespace palantir::media {
namespace {

constexpr unsigned kGL_DXT1 = 0x83F0;  // GL_COMPRESSED_RGB_S3TC_DXT1_EXT
constexpr unsigned kGL_DXT5 = 0x83F3;  // GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
constexpr unsigned kGL_BC7 = 0x8E8C;   // GL_COMPRESSED_RGBA_BPTC_UNORM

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
  else if (t.codec == "Hap7") { info.kind = HapKind::BC7; info.glFormat = kGL_BC7; info.bytesPerFrame = blocks * 16; }
  else {
    error = "codec '" + t.codec + "' is not supported (Hap, Hap Alpha, Hap Q and Hap R are; Hap Q Alpha is not yet)";
    return false;
  }
  if (t.width <= 0 || t.height <= 0) { error = "invalid frame size"; return false; }
  return true;
}

void serialCallback(HapDecodeWorkFunction fn, void* p, unsigned int count, void*) {
  for (unsigned int i = 0; i < count; ++i) fn(p, i);
}

}  // namespace

bool probeHap(const std::filesystem::path& path, HapInfo& info, std::string& error) {
  MovReader r;
  if (!r.open(path, error)) return false;
  return fillInfo(r.track(), info, error);
}

HapPlayer::~HapPlayer() {
  { std::lock_guard lk(m_); quit_ = true; }
  cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

bool HapPlayer::open(const std::filesystem::path& path, std::string& error) {
  if (!reader_.open(path, error)) return false;
  if (!fillInfo(reader_.track(), info_, error)) return false;
  worker_ = std::thread([this] { run(); });
  return true;
}

void HapPlayer::request(size_t frame) {
  {
    std::lock_guard lk(m_);
    if (hasWanted_ && wanted_ == frame) return;
    wanted_ = frame;
    hasWanted_ = true;
  }
  cv_.notify_one();
}

bool HapPlayer::takeReady(std::vector<uint8_t>& dxt, size_t& frame) {
  std::lock_guard lk(m_);
  if (decodedFrame_ == SIZE_MAX || decodedFrame_ == deliveredFrame_) return false;
  dxt.swap(ready_);  // caller's previous buffer becomes our next scratch
  frame = deliveredFrame_ = decodedFrame_;
  return true;
}

void HapPlayer::run() {
  std::vector<uint8_t> packet, out;
  for (;;) {
    size_t frame;
    {
      std::unique_lock lk(m_);
      cv_.wait(lk, [&] { return quit_ || (hasWanted_ && wanted_ != decodedFrame_); });
      if (quit_) return;
      frame = wanted_;
    }
    if (!reader_.readFrame(frame, packet)) continue;
    out.resize(info_.bytesPerFrame);
    unsigned long used = 0;
    unsigned int fmt = 0;
    const unsigned int r = HapDecode(packet.data(), static_cast<unsigned long>(packet.size()), 0, serialCallback,
                                     nullptr, out.data(), static_cast<unsigned long>(out.size()), &used, &fmt);
    std::lock_guard lk(m_);
    if (r == HapResult_No_Error) {
      ready_.swap(out);
      decodedFrame_ = frame;
    } else {
      decodedFrame_ = frame;  // skip bad frame instead of spinning on it
    }
  }
}

}  // namespace palantir::media
