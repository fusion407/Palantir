// Minimal OSC 1.0 codec (messages + bundles; int32, float32, string, T/F args)
// and a non-blocking UDP socket.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace palantir::control {

struct OscArg {
  char type = 'f';  // 'f', 'i', 's', 'T', 'F'
  float f = 0;
  int32_t i = 0;
  std::string s;
  float asFloat() const;
};

struct OscMessage {
  std::string address;
  std::vector<OscArg> args;
  OscMessage& add(float v) { args.push_back({'f', v, 0, {}}); return *this; }
  OscMessage& add(int32_t v) { args.push_back({'i', 0, v, {}}); return *this; }
  OscMessage& add(std::string v) { args.push_back({'s', 0, 0, std::move(v)}); return *this; }
  // First argument as a float (ints and T/F converted); `fallback` when there are none.
  float value(float fallback = 1.f) const { return args.empty() ? fallback : args[0].asFloat(); }
};

std::vector<uint8_t> encodeOsc(const OscMessage& m);
// Decodes one packet (a message or a bundle, possibly nested) into `out`. Returns false if malformed.
bool decodeOsc(const uint8_t* data, size_t size, std::vector<OscMessage>& out);

class UdpSocket {
 public:
  UdpSocket();
  ~UdpSocket();
  UdpSocket(const UdpSocket&) = delete;
  UdpSocket& operator=(const UdpSocket&) = delete;

  // Listen on 0.0.0.0:port. `shared` lets other programs bind the same port (Art-Net's fixed 6454).
  bool bind(uint16_t port, std::string& error, bool shared = false);
  void close();
  bool isBound() const { return bound_; }
  // Receives one datagram if available (non-blocking). Returns its size, 0 if none.
  size_t receive(uint8_t* buf, size_t cap);
  // Same, also giving the sender's IPv4 address.
  size_t receiveFrom(uint8_t* buf, size_t cap, std::string& fromIp);
  bool sendTo(const std::string& host, uint16_t port, const std::vector<uint8_t>& data);
  // Allows sending to broadcast addresses (creates an unbound sender socket if needed).
  void enableBroadcast();

 private:
  uintptr_t sock_;
  bool bound_ = false;
};

// This machine's IPv4 address on the default route ("" if none). Sends nothing.
std::string localIPv4();

}  // namespace palantir::control
