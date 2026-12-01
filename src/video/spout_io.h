// Spout (Windows GPU texture sharing between apps) — sender for the
// composition output and receivers used as clip sources. Wraps SpoutGL
// (Simplified BSD, https://github.com/leadedge/Spout2). No-ops elsewhere.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "render/gl.h"

namespace palantir::video {

// Names of the Spout senders currently running on this machine.
std::vector<std::string> spoutSenders();

class SpoutSender {
 public:
  SpoutSender();
  ~SpoutSender();
  // Sends a GL texture (bottom-up, GL convention). Creates the sender on first use.
  bool send(const std::string& name, GLuint tex, int w, int h);
  void release();
  bool active() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class SpoutReceiver {
 public:
  SpoutReceiver();
  ~SpoutReceiver();
  // Pulls the latest frame of `sender` into an internal texture. Returns false
  // until a sender is connected. The texture is top-down (DirectX convention).
  bool receive(const std::string& sender);
  GLuint texture() const;
  int width() const;
  int height() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::video
