// NDI® video over the network: a sender for the composition output and
// receivers used as clip sources. NDI® is a registered trademark of Vizrt NDI AB
// (https://ndi.video/).
//
// The NDI runtime is loaded at run time from the installed NDI Tools / Runtime
// (NDI_RUNTIME_DIR_V6), so Palantir runs without it and does not ship it.
// Built only when the NDI SDK headers are found (see CMakeLists.txt).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "render/gl.h"

namespace palantir::video {

// True if the NDI runtime could be loaded; otherwise `why` says what is missing.
bool ndiAvailable(std::string* why = nullptr);
constexpr const char* kNdiLink = "https://ndi.video/";

// Names of the NDI sources currently on the network ("MACHINE (name)"). A
// background finder keeps the list fresh; the first call starts it.
std::vector<std::string> ndiSources();

class NdiSender {
 public:
  NdiSender();
  ~NdiSender();
  // Sends RGBA8 pixels (top row first). Creates the sender on first use or when the name changes.
  bool sendRGBA(const std::string& name, const unsigned char* rgba, int w, int h, double fps = 60);
  // Reads a GL texture back (bottom-up, GL convention) and sends it.
  bool send(const std::string& name, GLuint tex, int w, int h, double fps = 60);
  // Sends sound with the picture: interleaved float samples (-1..1), `frames` per channel.
  // Only once the sender exists (after the first video frame); false otherwise.
  bool sendAudio(const float* interleaved, size_t frames, int channels, int sampleRate);
  int connections() const;  // receivers connected now
  void release();
  bool active() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class NdiReceiver {
 public:
  NdiReceiver();
  ~NdiReceiver();
  // Connects to `source` (once) and takes the newest frame, without waiting.
  // Returns true when a new frame was copied into `rgba` (top row first).
  bool receiveRGBA(const std::string& source, std::vector<unsigned char>& rgba, int& w, int& h);
  // Same, uploading into texture() (top-down, like Spout). False until the first frame.
  bool receive(const std::string& source);
  GLuint texture() const;
  int width() const;
  int height() const;
  // Sound the source sends, as counted while receiving (not played): channels and rate of
  // the latest audio frame, frames per channel so far, and the peak level of channels 1 and 2.
  struct AudioStats {
    int channels = 0, rate = 0;
    uint64_t frames = 0;
    float peak[2] = {0, 0};
  };
  AudioStats audioStats() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::video
