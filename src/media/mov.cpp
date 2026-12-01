#include "media/mov.h"

#include <algorithm>
#include <cstring>

namespace palantir::media {
namespace {

#ifdef _WIN32
int seek64(std::FILE* f, uint64_t off) { return _fseeki64(f, static_cast<long long>(off), SEEK_SET); }
uint64_t tell64(std::FILE* f) { return static_cast<uint64_t>(_ftelli64(f)); }
#else
int seek64(std::FILE* f, uint64_t off) { return fseeko(f, static_cast<off_t>(off), SEEK_SET); }
uint64_t tell64(std::FILE* f) { return static_cast<uint64_t>(ftello(f)); }
#endif

uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint64_t be64(const uint8_t* p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }

struct Span {
  const uint8_t* p;
  size_t n;
};

struct TrakInfo {
  bool isVideo = false, isSound = false;
  int channels = 0, bits = 0, rate = 0;  // sound sample description
  uint32_t timescale = 0;
  std::string codec;
  int w = 0, h = 0;
  uint32_t firstDelta = 0;
  std::vector<uint32_t> sizes;
  uint32_t constantSize = 0, sampleCount = 0;
  struct Stsc { uint32_t firstChunk, perChunk; };
  std::vector<Stsc> stsc;
  std::vector<uint64_t> chunks;
};

// Walks child atoms of `s`, calling fn(type, payload).
template <class Fn>
void forEachAtom(Span s, Fn&& fn) {
  size_t pos = 0;
  while (pos + 8 <= s.n) {
    uint64_t size = be32(s.p + pos);
    char type[5] = {};
    std::memcpy(type, s.p + pos + 4, 4);
    size_t header = 8;
    if (size == 1) {
      if (pos + 16 > s.n) return;
      size = be64(s.p + pos + 8);
      header = 16;
    } else if (size == 0) {
      size = s.n - pos;
    }
    if (size < header || pos + size > s.n) return;
    fn(std::string(type, 4), Span{s.p + pos + header, static_cast<size_t>(size - header)});
    pos += static_cast<size_t>(size);
  }
}

void parseTrak(Span trak, TrakInfo& t) {
  forEachAtom(trak, [&](const std::string& type, Span a) {
    if (type == "mdia" || type == "minf" || type == "stbl") { parseTrak(a, t); return; }
    if (type == "hdlr" && a.n >= 12) {
      if (std::memcmp(a.p + 8, "vide", 4) == 0) t.isVideo = true;
      if (std::memcmp(a.p + 8, "soun", 4) == 0) t.isSound = true;
    } else if (type == "mdhd" && a.n >= 24) {
      t.timescale = a.p[0] == 1 ? be32(a.p + 20) : be32(a.p + 12);
    } else if (type == "stsd" && a.n >= 8 + 8 + 28) {
      const uint8_t* e = a.p + 8;  // first sample description entry
      t.codec.assign(reinterpret_cast<const char*>(e + 4), 4);
      t.w = be16(e + 32);
      t.h = be16(e + 34);
      // Sound description (version 0): channels, sample size, 16.16 sample rate.
      t.channels = be16(e + 24);
      t.bits = be16(e + 26);
      t.rate = static_cast<int>(be32(e + 32) >> 16);
    } else if (type == "stts" && a.n >= 16) {
      if (be32(a.p + 4) > 0) t.firstDelta = be32(a.p + 12);
    } else if (type == "stsz" && a.n >= 12) {
      t.constantSize = be32(a.p + 4);
      t.sampleCount = be32(a.p + 8);
      if (t.constantSize == 0 && a.n >= 12 + size_t(t.sampleCount) * 4) {
        t.sizes.resize(t.sampleCount);
        for (uint32_t i = 0; i < t.sampleCount; ++i) t.sizes[i] = be32(a.p + 12 + i * 4);
      }
    } else if (type == "stsc" && a.n >= 8) {
      uint32_t n = be32(a.p + 4);
      for (uint32_t i = 0; i < n && 8 + (i + 1) * 12 <= a.n; ++i)
        t.stsc.push_back({be32(a.p + 8 + i * 12), be32(a.p + 12 + i * 12)});
    } else if ((type == "stco" || type == "co64") && a.n >= 8) {
      uint32_t n = be32(a.p + 4);
      const bool wide = type == "co64";
      for (uint32_t i = 0; i < n; ++i) {
        size_t off = 8 + size_t(i) * (wide ? 8 : 4);
        if (off + (wide ? 8 : 4) > a.n) break;
        t.chunks.push_back(wide ? be64(a.p + off) : be32(a.p + off));
      }
    }
  });
}

// ---- writer helpers --------------------------------------------------------
struct Buf {
  std::vector<uint8_t> d;
  void u8(uint8_t v) { d.push_back(v); }
  void u16(uint16_t v) { u8(uint8_t(v >> 8)); u8(uint8_t(v)); }
  void u32(uint32_t v) { u16(uint16_t(v >> 16)); u16(uint16_t(v)); }
  void tag(const char* t) { d.insert(d.end(), t, t + 4); }
  void zeros(size_t n) { d.insert(d.end(), n, 0); }
  size_t begin(const char* type) { size_t at = d.size(); u32(0); tag(type); return at; }
  void end(size_t at) {
    uint32_t sz = uint32_t(d.size() - at);
    d[at] = uint8_t(sz >> 24); d[at + 1] = uint8_t(sz >> 16); d[at + 2] = uint8_t(sz >> 8); d[at + 3] = uint8_t(sz);
  }
  void matrix() { u32(0x00010000); u32(0); u32(0); u32(0); u32(0x00010000); u32(0); u32(0); u32(0); u32(0x40000000); }
};

}  // namespace

MovReader::~MovReader() { if (f_) std::fclose(f_); }

bool MovReader::open(const std::filesystem::path& path, std::string& error) {
  if (openImpl(path, error)) return true;
  if (f_) { std::fclose(f_); f_ = nullptr; }
  return false;
}

bool MovReader::openImpl(const std::filesystem::path& path, std::string& error) {
#ifdef _WIN32
  f_ = _wfopen(path.wstring().c_str(), L"rb");
#else
  f_ = std::fopen(path.string().c_str(), "rb");
#endif
  if (!f_) { error = "cannot open file"; return false; }

  // Find the top-level moov atom (may come before or after mdat).
  std::vector<uint8_t> moov;
  uint64_t pos = 0;
  for (;;) {
    uint8_t h[16];
    if (seek64(f_, pos) != 0 || std::fread(h, 1, 8, f_) != 8) break;
    uint64_t size = be32(h);
    uint64_t header = 8;
    if (size == 1) {
      if (std::fread(h + 8, 1, 8, f_) != 8) break;
      size = be64(h + 8);
      header = 16;
    } else if (size == 0) {
      seek64(f_, 0); std::fseek(f_, 0, SEEK_END);
      size = tell64(f_) - pos;
    }
    if (size < header) break;
    if (std::memcmp(h + 4, "moov", 4) == 0) {
      if (size > (256ull << 20)) { error = "moov atom too large"; return false; }
      moov.resize(static_cast<size_t>(size - header));
      seek64(f_, pos + header);
      if (std::fread(moov.data(), 1, moov.size(), f_) != moov.size()) { error = "truncated moov"; return false; }
      break;
    }
    pos += size;
  }
  if (moov.empty()) { error = "no moov atom (not a QuickTime file?)"; return false; }

  bool found = false;
  forEachAtom(Span{moov.data(), moov.size()}, [&](const std::string& type, Span a) {
    if (type != "trak") return;
    TrakInfo t;
    parseTrak(a, t);
    if (t.isSound && audio_.channels == 0 && t.channels > 0 && t.bits == 16) {
      // PCM: one "sample" per sample frame; chunk sizes come from stsc.
      audio_.codec = t.codec;
      audio_.channels = t.channels;
      audio_.bits = t.bits;
      audio_.rate = t.rate;
      const uint64_t total = t.constantSize ? t.sampleCount : t.sizes.size();
      uint64_t left = total;
      for (size_t c = 0; c < t.chunks.size() && left > 0; ++c) {
        uint32_t per = 1;
        for (auto& e : t.stsc) if (e.firstChunk <= c + 1) per = e.perChunk;
        const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(per, left));
        audio_.chunks.push_back({t.chunks[c], n});
        audio_.frames += n;
        left -= n;
      }
      return;
    }
    if (found || !t.isVideo) return;
    found = true;
    track_.codec = t.codec;
    track_.width = t.w;
    track_.height = t.h;
    track_.timescale = t.timescale;
    track_.fps = (t.firstDelta && t.timescale) ? double(t.timescale) / t.firstDelta : 30.0;
    const uint32_t count = t.constantSize ? t.sampleCount : uint32_t(t.sizes.size());
    track_.sizes = t.constantSize ? std::vector<uint32_t>(count, t.constantSize) : t.sizes;
    // Expand chunk table into per-sample offsets.
    track_.offsets.reserve(count);
    size_t sample = 0;
    for (size_t c = 0; c < t.chunks.size() && sample < count; ++c) {
      uint32_t per = 1;
      for (auto& e : t.stsc) if (e.firstChunk <= c + 1) per = e.perChunk;
      uint64_t off = t.chunks[c];
      for (uint32_t i = 0; i < per && sample < count; ++i, ++sample) {
        track_.offsets.push_back(off);
        off += track_.sizes[sample];
      }
    }
    track_.sizes.resize(track_.offsets.size());
  });
  if (!found) { error = "no video track"; return false; }
  if (track_.frameCount() == 0) { error = "video track has no samples"; return false; }
  return true;
}

bool MovReader::readAudio(std::vector<int16_t>& out) {
  out.clear();
  if (!f_ || audio_.channels == 0) return false;
  const bool bigEndian = audio_.codec == "twos";  // "sowt" is little-endian
  std::vector<uint8_t> bytes;
  for (auto& [off, n] : audio_.chunks) {
    bytes.resize(static_cast<size_t>(n) * audio_.channels * 2);
    if (seek64(f_, off) != 0 || std::fread(bytes.data(), 1, bytes.size(), f_) != bytes.size()) return false;
    for (size_t i = 0; i + 1 < bytes.size(); i += 2)
      out.push_back(static_cast<int16_t>(bigEndian ? (bytes[i] << 8) | bytes[i + 1] : bytes[i] | (bytes[i + 1] << 8)));
  }
  return true;
}

bool MovReader::readFrame(size_t index, std::vector<uint8_t>& out) {
  if (!f_ || index >= track_.frameCount()) return false;
  out.resize(track_.sizes[index]);
  if (seek64(f_, track_.offsets[index]) != 0) return false;
  return std::fread(out.data(), 1, out.size(), f_) == out.size();
}

bool MovWriter::open(const std::filesystem::path& path, const char fourcc[4], int width, int height,
                     uint32_t fpsNum) {
#ifdef _WIN32
  f_ = _wfopen(path.wstring().c_str(), L"wb");
#else
  f_ = std::fopen(path.string().c_str(), "wb");
#endif
  if (!f_) return false;
  std::memcpy(fourcc_, fourcc, 4);
  w_ = width; h_ = height; fps_ = fpsNum;
  // A writer can be reused (the recorder does): start every file with empty tables.
  offsets_.clear();
  sizes_.clear();
  audioRate_ = audioChannels_ = 0;
  audioFrames_ = 0;
  audioChunks_.clear();
  Buf b;
  size_t ftyp = b.begin("ftyp"); b.tag("qt  "); b.u32(0x200); b.tag("qt  "); b.end(ftyp);
  std::fwrite(b.d.data(), 1, b.d.size(), f_);
  mdatStart_ = tell64(f_);
  const uint8_t mdatHeader[8] = {0, 0, 0, 0, 'm', 'd', 'a', 't'};
  std::fwrite(mdatHeader, 1, 8, f_);
  return true;
}

void MovWriter::addFrame(const void* data, size_t size) {
  offsets_.push_back(tell64(f_));
  sizes_.push_back(uint32_t(size));
  std::fwrite(data, 1, size, f_);
}

void MovWriter::repeatFrame() {
  if (offsets_.empty()) return;
  offsets_.push_back(offsets_.back());  // same data again: costs no bytes
  sizes_.push_back(sizes_.back());
}

void MovWriter::enableAudio(int sampleRate, int channels) {
  audioRate_ = sampleRate;
  audioChannels_ = channels;
}

void MovWriter::addAudio(const int16_t* samples, size_t frames) {
  if (!f_ || audioChannels_ <= 0 || frames == 0) return;
  audioChunks_.push_back({tell64(f_), static_cast<uint32_t>(frames)});
  audioFrames_ += frames;
  // "sowt": 16-bit little-endian PCM, interleaved.
  std::vector<uint8_t> le(frames * static_cast<size_t>(audioChannels_) * 2);
  for (size_t i = 0; i < frames * static_cast<size_t>(audioChannels_); ++i) {
    le[i * 2] = static_cast<uint8_t>(samples[i] & 0xFF);
    le[i * 2 + 1] = static_cast<uint8_t>((samples[i] >> 8) & 0xFF);
  }
  std::fwrite(le.data(), 1, le.size(), f_);
}

bool MovWriter::finish() {
  if (!f_) return false;
  const uint64_t end = tell64(f_);
  const uint32_t mdatSize = uint32_t(end - mdatStart_);
  const uint8_t sz[4] = {uint8_t(mdatSize >> 24), uint8_t(mdatSize >> 16), uint8_t(mdatSize >> 8), uint8_t(mdatSize)};
  seek64(f_, mdatStart_);
  std::fwrite(sz, 1, 4, f_);
  seek64(f_, end);

  const uint32_t n = uint32_t(sizes_.size());
  const bool audio = audioChannels_ > 0 && audioFrames_ > 0;
  // Durations in the movie timescale (frames): the audio track may be a little longer.
  const uint32_t audioDur = audio ? static_cast<uint32_t>(audioFrames_ * fps_ / static_cast<uint64_t>(audioRate_)) : 0;
  Buf b;
  size_t moov = b.begin("moov");
  size_t mvhd = b.begin("mvhd");
  b.u32(0); b.u32(0); b.u32(0); b.u32(fps_); b.u32(std::max(n, audioDur)); b.u32(0x00010000); b.u16(0x0100); b.zeros(10);
  b.matrix(); b.zeros(24); b.u32(audio ? 3 : 2);
  b.end(mvhd);
  size_t trak = b.begin("trak");
  size_t tkhd = b.begin("tkhd");
  b.u32(0x0000000F); b.u32(0); b.u32(0); b.u32(1); b.u32(0); b.u32(n); b.zeros(8);
  b.u16(0); b.u16(0); b.u16(0); b.u16(0); b.matrix(); b.u32(uint32_t(w_) << 16); b.u32(uint32_t(h_) << 16);
  b.end(tkhd);
  size_t mdia = b.begin("mdia");
  size_t mdhd = b.begin("mdhd");
  b.u32(0); b.u32(0); b.u32(0); b.u32(fps_); b.u32(n); b.u16(0); b.u16(0);
  b.end(mdhd);
  size_t hdlr = b.begin("hdlr");
  b.u32(0); b.tag("mhlr"); b.tag("vide"); b.u32(0); b.u32(0); b.u32(0); b.u8(0);
  b.end(hdlr);
  size_t minf = b.begin("minf");
  size_t vmhd = b.begin("vmhd"); b.u32(1); b.u16(0x40); b.zeros(6); b.end(vmhd);
  size_t dhdlr = b.begin("hdlr");
  b.u32(0); b.tag("dhlr"); b.tag("alis"); b.u32(0); b.u32(0); b.u32(0); b.u8(0);
  b.end(dhdlr);
  size_t dinf = b.begin("dinf");
  size_t dref = b.begin("dref"); b.u32(0); b.u32(1);
  size_t alis = b.begin("alis"); b.u32(1); b.end(alis);
  b.end(dref); b.end(dinf);
  size_t stbl = b.begin("stbl");
  size_t stsd = b.begin("stsd"); b.u32(0); b.u32(1);
  size_t entry = b.begin(fourcc_);
  b.zeros(6); b.u16(1);                       // reserved, data ref index
  b.u16(0); b.u16(0); b.tag("PLNT");          // version, revision, vendor
  b.u32(0); b.u32(512);                       // temporal, spatial quality
  b.u16(uint16_t(w_)); b.u16(uint16_t(h_));
  b.u32(0x00480000); b.u32(0x00480000);       // 72 dpi
  b.u32(0); b.u16(1);                         // data size, frame count
  b.u8(3); b.tag("Hap "); b.zeros(32 - 5);    // pascal compressor name "Hap"
  b.u16(24); b.u16(0xFFFF);                   // depth, color table id
  b.end(entry);
  b.end(stsd);
  size_t stts = b.begin("stts"); b.u32(0); b.u32(1); b.u32(n); b.u32(1); b.end(stts);
  size_t stsc = b.begin("stsc"); b.u32(0); b.u32(1); b.u32(1); b.u32(1); b.u32(1); b.end(stsc);
  size_t stsz = b.begin("stsz"); b.u32(0); b.u32(0); b.u32(n); for (auto s : sizes_) b.u32(s); b.end(stsz);
  size_t stco = b.begin("stco"); b.u32(0); b.u32(n); for (auto o : offsets_) b.u32(uint32_t(o)); b.end(stco);
  b.end(stbl); b.end(minf); b.end(mdia); b.end(trak);
  if (audio) {
    // Sound track: 16-bit little-endian PCM ("sowt"), one sample per sample frame.
    const uint32_t frames = static_cast<uint32_t>(audioFrames_);
    size_t atrak = b.begin("trak");
    size_t atkhd = b.begin("tkhd");
    b.u32(0x0000000F); b.u32(0); b.u32(0); b.u32(2); b.u32(0); b.u32(audioDur); b.zeros(8);
    b.u16(0); b.u16(0); b.u16(0x0100); b.u16(0); b.matrix(); b.u32(0); b.u32(0);  // volume 1.0, no size
    b.end(atkhd);
    size_t amdia = b.begin("mdia");
    size_t amdhd = b.begin("mdhd");
    b.u32(0); b.u32(0); b.u32(0); b.u32(uint32_t(audioRate_)); b.u32(frames); b.u16(0); b.u16(0);
    b.end(amdhd);
    size_t ahdlr = b.begin("hdlr");
    b.u32(0); b.tag("mhlr"); b.tag("soun"); b.u32(0); b.u32(0); b.u32(0); b.u8(0);
    b.end(ahdlr);
    size_t aminf = b.begin("minf");
    size_t smhd = b.begin("smhd"); b.u32(0); b.u16(0); b.u16(0); b.end(smhd);
    size_t adhdlr = b.begin("hdlr");
    b.u32(0); b.tag("dhlr"); b.tag("alis"); b.u32(0); b.u32(0); b.u32(0); b.u8(0);
    b.end(adhdlr);
    size_t adinf = b.begin("dinf");
    size_t adref = b.begin("dref"); b.u32(0); b.u32(1);
    size_t aalis = b.begin("alis"); b.u32(1); b.end(aalis);
    b.end(adref); b.end(adinf);
    size_t astbl = b.begin("stbl");
    size_t astsd = b.begin("stsd"); b.u32(0); b.u32(1);
    size_t aentry = b.begin("sowt");
    b.zeros(6); b.u16(1);                                        // reserved, data ref index
    b.u16(0); b.u16(0); b.u32(0);                                // version 0, revision, vendor
    b.u16(uint16_t(audioChannels_)); b.u16(16);                  // channels, bits per sample
    b.u16(0); b.u16(0);                                          // compression id, packet size
    b.u32(uint32_t(audioRate_) << 16);                           // sample rate, 16.16
    b.end(aentry);
    b.end(astsd);
    size_t astts = b.begin("stts"); b.u32(0); b.u32(1); b.u32(frames); b.u32(1); b.end(astts);
    // One stsc entry per run of chunks with the same sample count.
    std::vector<std::pair<uint32_t, uint32_t>> runs;  // first chunk (1-based), samples per chunk
    for (size_t c = 0; c < audioChunks_.size(); ++c)
      if (runs.empty() || runs.back().second != audioChunks_[c].frames) runs.push_back({uint32_t(c + 1), audioChunks_[c].frames});
    size_t astsc = b.begin("stsc"); b.u32(0); b.u32(uint32_t(runs.size()));
    for (auto& [first, per] : runs) { b.u32(first); b.u32(per); b.u32(1); }
    b.end(astsc);
    size_t astsz = b.begin("stsz"); b.u32(0); b.u32(1); b.u32(frames); b.end(astsz);  // constant size 1 (PCM)
    size_t astco = b.begin("stco"); b.u32(0); b.u32(uint32_t(audioChunks_.size()));
    for (auto& ch : audioChunks_) b.u32(uint32_t(ch.offset));
    b.end(astco);
    b.end(astbl); b.end(aminf); b.end(amdia); b.end(atrak);
  }
  b.end(moov);
  std::fwrite(b.d.data(), 1, b.d.size(), f_);
  std::fclose(f_);
  f_ = nullptr;
  return true;
}

}  // namespace palantir::media
