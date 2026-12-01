#include "control/artnet.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>

namespace palantir::control {
namespace {

constexpr uint16_t kOpPoll = 0x2000, kOpPollReply = 0x2100;
constexpr size_t kReplySize = 239;

bool header(const uint8_t* d, size_t n, uint16_t op) {
  return n >= 10 && std::memcmp(d, "Art-Net", 8) == 0 && (d[8] | (d[9] << 8)) == op;
}

std::string field(const uint8_t* d, size_t len) {
  size_t n = 0;
  while (n < len && d[n]) ++n;
  return std::string(reinterpret_cast<const char*>(d), n);
}

void putField(std::vector<uint8_t>& p, size_t at, size_t len, const std::string& s) {
  std::memcpy(&p[at], s.data(), std::min(s.size(), len - 1));  // always 0-terminated
}

}  // namespace

std::vector<uint8_t> artPollPacket() {
  std::vector<uint8_t> p(14, 0);
  std::memcpy(p.data(), "Art-Net", 8);
  p[8] = kOpPoll & 0xFF;
  p[9] = kOpPoll >> 8;
  p[10] = 0;   // ProtVerHi
  p[11] = 14;  // ProtVerLo
  p[12] = 0;   // Flags: reply to polls only (no unsolicited replies, no diagnostics)
  p[13] = 0;   // DiagPriority
  return p;
}

bool isArtPoll(const uint8_t* d, size_t n) { return n >= 12 && header(d, n, kOpPoll); }

std::vector<uint8_t> artPollReplyPacket(const ArtNode& node, const uint8_t mac[6]) {
  std::vector<uint8_t> p(kReplySize, 0);
  std::memcpy(p.data(), "Art-Net", 8);
  p[8] = kOpPollReply & 0xFF;
  p[9] = kOpPollReply >> 8;
  unsigned a = 0, b = 0, c = 0, e = 0;
  if (std::sscanf(node.ip.c_str(), "%u.%u.%u.%u", &a, &b, &c, &e) == 4) {
    p[10] = static_cast<uint8_t>(a); p[11] = static_cast<uint8_t>(b); p[12] = static_cast<uint8_t>(c); p[13] = static_cast<uint8_t>(e);
  }
  p[14] = kArtNetPort & 0xFF;  // port, little-endian
  p[15] = kArtNetPort >> 8;
  p[17] = 1;  // VersInfo (firmware) 0.1
  const int first = node.outputs.empty() ? 0 : node.outputs.front();
  p[18] = static_cast<uint8_t>((first >> 8) & 0x7F);  // NetSwitch
  p[19] = static_cast<uint8_t>((first >> 4) & 0x0F);  // SubSwitch
  p[23] = 0xD0;  // Status1: indicators normal, Port-Address set by network
  putField(p, 26, 18, node.shortName);
  putField(p, 44, 64, node.longName);
  putField(p, 108, 64, node.report.empty() ? "#0001 [0000] Ok" : node.report);
  const size_t ports = std::min<size_t>(4, node.outputs.size());
  p[173] = static_cast<uint8_t>(ports);  // NumPortsLo
  for (size_t i = 0; i < ports; ++i) {
    p[174 + i] = 0x80;                                                  // PortTypes: outputs DMX512
    p[182 + i] = 0x80;                                                  // GoodOutputA: data being transmitted
    p[190 + i] = static_cast<uint8_t>(node.outputs[i] & 0x0F);          // SwOut
  }
  p[200] = static_cast<uint8_t>(node.style);
  std::memcpy(&p[201], mac, 6);
  std::memcpy(&p[207], &p[10], 4);  // BindIp = our IP
  p[211] = static_cast<uint8_t>(std::max(1, node.bindIndex));
  p[212] = 0x08;  // Status2: supports 15-bit Port-Addresses (Art-Net 3+)
  return p;
}

bool parseArtPollReply(const uint8_t* d, size_t n, ArtNode& out) {
  // Older nodes send shorter replies; everything up to the MAC address (207 bytes) is required.
  if (n < 207 || !header(d, n, kOpPollReply)) return false;
  ArtNode node;
  char ip[16];
  std::snprintf(ip, sizeof ip, "%u.%u.%u.%u", d[10], d[11], d[12], d[13]);
  node.ip = ip;
  node.shortName = field(d + 26, 18);
  node.longName = field(d + 44, 64);
  node.report = field(d + 108, 64);
  const int net = d[18] & 0x7F, sub = d[19] & 0x0F;
  const int ports = std::min(4, (d[172] << 8 | d[173]));
  for (int i = 0; i < ports; ++i) {
    const uint8_t type = d[174 + i];
    if (type & 0x80) node.outputs.push_back(net << 8 | sub << 4 | (d[190 + i] & 0x0F));  // Art-Net -> DMX
    if (type & 0x40) node.inputs.push_back(net << 8 | sub << 4 | (d[186 + i] & 0x0F));   // DMX -> Art-Net
  }
  node.style = d[200];
  char mac[18];
  std::snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x", d[201], d[202], d[203], d[204], d[205], d[206]);
  node.mac = mac;
  node.bindIndex = n > 211 ? d[211] : 0;
  out = std::move(node);
  return true;
}

ArtNetDiscovery::ArtNetDiscovery() {
  std::mt19937 rng(static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count()));
  for (auto& b : mac_) b = static_cast<uint8_t>(rng());
  mac_[0] = static_cast<uint8_t>((mac_[0] & 0xFC) | 0x02);  // locally administered, unicast
}

bool ArtNetDiscovery::start(std::string& error) {
  if (running_) return true;
  if (!sock_.bind(kArtNetPort, error, /*shared=*/true)) return false;
  sock_.enableBroadcast();
  ip_ = localIPv4();
  running_ = true;
  nextPoll_ = 0;
  return true;
}

void ArtNetDiscovery::stop() {
  sock_.close();
  running_ = false;
  nodes_.clear();
}

void ArtNetDiscovery::update(double now) {
  if (!running_) return;
  uint8_t buf[1024];
  std::string from;
  while (const size_t n = sock_.receiveFrom(buf, sizeof buf, from)) {
    if (isArtPoll(buf, n)) {
      // Every Art-Net device answers polls; we are a controller with no ports.
      ArtNode self;
      self.ip = ip_;
      self.shortName = "Palantir";
      self.longName = "Palantir VJ (controller)";
      self.style = 1;  // StController
      const auto reply = artPollReplyPacket(self, mac_);
      // Broadcast the reply (the Art-Net 3 way, still accepted by Art-Net 4 controllers): every
      // Art-Net program shares port 6454, and Windows hands a unicast datagram to only one of the
      // sockets on a machine, so a unicast reply can miss a poller on this PC.
      if (sock_.sendTo("255.255.255.255", kArtNetPort, reply)) ++replies_;
      continue;
    }
    ArtNode node;
    if (!parseArtPollReply(buf, n, node)) continue;
    if (std::memcmp(buf + 201, mac_, 6) == 0) continue;  // our own reply
    if (node.ip == "0.0.0.0" && !from.empty()) node.ip = from;
    node.lastSeen = now;
    auto it = std::find_if(nodes_.begin(), nodes_.end(),
                           [&](const ArtNode& o) {  // MAC too: several Art-Net programs can share one IP
                             return o.ip == node.ip && o.bindIndex == node.bindIndex && o.mac == node.mac;
                           });
    if (it == nodes_.end()) nodes_.push_back(std::move(node));
    else *it = std::move(node);
  }
  std::erase_if(nodes_, [&](const ArtNode& o) { return now - o.lastSeen > kTimeout; });
  std::sort(nodes_.begin(), nodes_.end(), [](const ArtNode& a, const ArtNode& b) {
    return a.ip != b.ip ? a.ip < b.ip : a.bindIndex < b.bindIndex;
  });
  if (now >= nextPoll_) {
    if (sock_.sendTo("255.255.255.255", kArtNetPort, artPollPacket())) ++polls_;
    nextPoll_ = now + kPollInterval;
  }
}

}  // namespace palantir::control
