// Art-Net discovery (Art-Net 4): ArtPoll / ArtPollReply on UDP 6454.
//
// A controller broadcasts ArtPoll every few seconds; every node (LED
// controller, DMX gateway, other software) answers with an ArtPollReply
// giving its IP, names and the universes of its ports. Palantir collects
// those replies, and answers polls itself as a controller with no ports.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "control/osc.h"

namespace palantir::control {

constexpr uint16_t kArtNetPort = 6454;

struct ArtNode {
  std::string ip;
  std::string shortName, longName, report;
  std::string mac;                  // "aa:bb:cc:dd:ee:ff" (zeros if not given)
  int bindIndex = 0;                // nodes with more than 4 ports send several replies
  int style = 0;                    // 0 node, 1 controller, 2 media server, ...
  std::vector<int> outputs;         // universes (15-bit port addresses) the node outputs as DMX
  std::vector<int> inputs;          // universes it receives from DMX and sends as Art-Net
  double lastSeen = 0;
  bool operator==(const ArtNode&) const = default;
};

// ArtPoll: ask every node to reply.
std::vector<uint8_t> artPollPacket();
bool isArtPoll(const uint8_t* d, size_t n);
// ArtPollReply. `outputs` fills up to 4 output ports (all in one Net/Sub-Net, as the format requires).
std::vector<uint8_t> artPollReplyPacket(const ArtNode& node, const uint8_t mac[6]);
bool parseArtPollReply(const uint8_t* d, size_t n, ArtNode& out);

class ArtNetDiscovery {
 public:
  ArtNetDiscovery();
  // Binds 6454 (shared with other Art-Net programs) and starts polling.
  bool start(std::string& error);
  void stop();
  bool running() const { return running_; }
  // Call every frame: answers polls, collects replies, polls every 3 s, forgets nodes after 10 s.
  void update(double now);
  // Polls right away (the UI's "Find nodes").
  void pollNow() { nextPoll_ = 0; }
  const std::vector<ArtNode>& nodes() const { return nodes_; }
  uint64_t pollsSent() const { return polls_; }
  uint64_t repliesSent() const { return replies_; }

  static constexpr double kPollInterval = 3.0, kTimeout = 10.0;

 private:
  UdpSocket sock_;
  bool running_ = false;
  double nextPoll_ = 0;
  std::vector<ArtNode> nodes_;
  uint8_t mac_[6];      // random per run: lets us skip our own replies
  std::string ip_;      // our address, put in our replies
  uint64_t polls_ = 0, replies_ = 0;
};

}  // namespace palantir::control
