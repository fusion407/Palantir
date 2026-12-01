#include "control/dmx.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <random>

namespace palantir::control {
namespace {

void put16be(std::vector<uint8_t>& b, size_t at, uint16_t v) {
  b[at] = static_cast<uint8_t>(v >> 8);
  b[at + 1] = static_cast<uint8_t>(v & 0xFF);
}

}  // namespace

std::vector<uint8_t> artDmxPacket(int universe, uint8_t sequence, const std::vector<uint8_t>& data) {
  size_t len = std::min<size_t>(512, std::max<size_t>(2, data.size()));
  if (len % 2) ++len;
  std::vector<uint8_t> p(18 + len, 0);
  std::memcpy(p.data(), "Art-Net", 8);  // includes the terminating 0
  p[8] = 0x00;                          // OpOutput / OpDmx = 0x5000, little-endian
  p[9] = 0x50;
  p[10] = 0;                            // protocol version 14
  p[11] = 14;
  p[12] = sequence;
  p[13] = 0;                            // physical port
  p[14] = static_cast<uint8_t>(universe & 0xFF);         // SubUni
  p[15] = static_cast<uint8_t>((universe >> 8) & 0x7F);  // Net
  put16be(p, 16, static_cast<uint16_t>(len));
  std::copy(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(std::min(len, data.size())), p.begin() + 18);
  return p;
}

std::vector<uint8_t> sacnPacket(int universe, uint8_t sequence, const std::vector<uint8_t>& data,
                                const std::array<uint8_t, 16>& cid, const std::string& sourceName) {
  const size_t slots = std::min<size_t>(512, data.size());
  std::vector<uint8_t> p(126 + slots, 0);
  // Root layer.
  put16be(p, 0, 0x0010);  // preamble size
  put16be(p, 2, 0x0000);  // post-amble size
  std::memcpy(&p[4], "ASC-E1.17\0\0\0", 12);
  put16be(p, 16, static_cast<uint16_t>(0x7000 | (110 + slots)));
  p[21] = 0x04;  // VECTOR_ROOT_E131_DATA
  std::copy(cid.begin(), cid.end(), p.begin() + 22);
  // Framing layer.
  put16be(p, 38, static_cast<uint16_t>(0x7000 | (88 + slots)));
  p[43] = 0x02;  // VECTOR_E131_DATA_PACKET
  std::strncpy(reinterpret_cast<char*>(&p[44]), sourceName.c_str(), 63);
  p[108] = 100;  // priority
  p[111] = sequence;
  p[112] = 0;    // options
  put16be(p, 113, static_cast<uint16_t>(std::clamp(universe, 1, 63999)));
  // DMP layer.
  put16be(p, 115, static_cast<uint16_t>(0x7000 | (11 + slots)));
  p[117] = 0x02;  // VECTOR_DMP_SET_PROPERTY
  p[118] = 0xA1;  // address & data type
  put16be(p, 119, 0x0000);  // first property address
  put16be(p, 121, 0x0001);  // address increment
  put16be(p, 123, static_cast<uint16_t>(slots + 1));
  p[125] = 0x00;  // DMX start code
  std::copy(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(slots), p.begin() + 126);
  return p;
}

std::string sacnMulticastAddress(int universe) {
  universe = std::clamp(universe, 1, 63999);
  return "239.255." + std::to_string(universe >> 8) + "." + std::to_string(universe & 0xFF);
}

DmxSender::DmxSender() {
  std::mt19937_64 rng(static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
  for (auto& b : cid_) b = static_cast<uint8_t>(rng());
}

void DmxSender::send(const core::LedFixture& f, const std::vector<core::DmxFrame>& frames) {
  const bool sacn = f.protocol == core::DmxProtocol::Sacn;
  sock_.enableBroadcast();
  for (const auto& fr : frames) {
    uint8_t& seq = sequence_[{sacn ? 1 : 0, fr.universe}];
    ++seq;
    if (!sacn && seq == 0) seq = 1;  // Art-Net: 0 disables sequencing
    const std::string host = !f.host.empty() ? f.host : (sacn ? sacnMulticastAddress(fr.universe) : "255.255.255.255");
    const auto packet = sacn ? sacnPacket(fr.universe, seq, fr.data, cid_, "Palantir") : artDmxPacket(fr.universe, seq, fr.data);
    if (sock_.sendTo(host, sacn ? 5568 : 6454, packet)) ++sent_;
  }
}

}  // namespace palantir::control
