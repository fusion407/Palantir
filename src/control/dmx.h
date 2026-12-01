// DMX over IP: Art-Net (ArtDmx, UDP 6454) and sACN / ANSI E1.31 (UDP 5568).
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "control/osc.h"
#include "core/output.h"

namespace palantir::control {

// Art-Net universe = 15-bit port address (net << 8 | subnet << 4 | universe).
std::vector<uint8_t> artDmxPacket(int universe, uint8_t sequence, const std::vector<uint8_t>& data);
// sACN universe 1..63999.
std::vector<uint8_t> sacnPacket(int universe, uint8_t sequence, const std::vector<uint8_t>& data,
                                const std::array<uint8_t, 16>& cid, const std::string& sourceName);
// sACN multicast group for a universe: 239.255.hi.lo
std::string sacnMulticastAddress(int universe);

class DmxSender {
 public:
  DmxSender();
  // Sends a fixture's frames using its protocol and host.
  void send(const core::LedFixture& f, const std::vector<core::DmxFrame>& frames);
  uint64_t packetsSent() const { return sent_; }

 private:
  UdpSocket sock_;
  std::array<uint8_t, 16> cid_{};
  std::map<std::pair<int, int>, uint8_t> sequence_;  // (protocol, universe)
  uint64_t sent_ = 0;
};

}  // namespace palantir::control
