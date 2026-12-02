// OSCQuery: lets OSC controllers (TouchOSC, Chataigne, Vezér, ...) discover the
// built-in /palantir/... address space instead of having it typed in.
//
// The address tree is served as JSON over HTTP on a TCP port with the same number
// as the OSC input port (https://github.com/Vidvox/OSCQueryProposal):
//   GET /                 the whole tree
//   GET /palantir/layers  one branch
//   GET /palantir/layers/1/opacity?VALUE   one attribute
//   GET /?HOST_INFO       name, OSC port and transport, supported extensions
// It is advertised over DNS-SD (mDNS) as "_oscjson._tcp", with the OSC port as
// "_osc._udp", so apps on the network find it by name.
#pragma once

#include <memory>
#include <string>

#include "core/engine.h"

namespace palantir::control {

// The reply to an OSCQuery request: `status` 200 with a JSON body, 204 for a known but
// value-less attribute, or 404 / 400.
struct OscQueryReply {
  int status = 200;
  std::string body;
};
OscQueryReply oscQuery(const core::Engine& engine, const std::string& path, const std::string& query, int oscPort);

// DNS-SD advertisement (Windows 10 1809+ through DnsServiceRegister; a no-op elsewhere).
class DnsSdAdvert {
 public:
  DnsSdAdvert();
  ~DnsSdAdvert();
  DnsSdAdvert(const DnsSdAdvert&) = delete;
  DnsSdAdvert& operator=(const DnsSdAdvert&) = delete;
  // Registers "<instance>._oscjson._tcp.local" on httpPort and "<instance>._osc._udp.local" on oscPort.
  bool start(const std::string& instance, int httpPort, int oscPort, std::string& error);
  void stop();
  bool running() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::control
