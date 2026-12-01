// Video capture devices (webcams, USB capture cards, virtual cameras) as clip
// sources, through Windows Media Foundation. Each device is captured on its own
// thread and shared by every clip that uses it (a device can usually be opened
// only once). No-ops on other platforms.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "render/gl.h"

namespace palantir::video {

// Friendly names of the capture devices, from the last scan. The first call
// scans synchronously; refreshCameraDevices() rescans in the background.
std::vector<std::string> cameraDevices();
void refreshCameraDevices();

struct CameraStatus {
  bool open = false;
  std::string error;   // why the device can't be used ("" if fine)
  int width = 0, height = 0;
  double fps = 0;      // measured capture rate
  uint64_t frames = 0; // frames captured so far
};

class CameraReceiver {
 public:
  CameraReceiver();
  ~CameraReceiver();
  CameraReceiver(const CameraReceiver&) = delete;
  CameraReceiver& operator=(const CameraReceiver&) = delete;

  // Opens `device` (once; shared with other receivers of the same device) and
  // copies the newest frame, if there is a new one, into `rgba` (top row first).
  bool receiveRGBA(const std::string& device, std::vector<unsigned char>& rgba, int& w, int& h);
  // Same, uploading into texture() (top-down, like Spout and NDI). False until the first frame.
  bool receive(const std::string& device);
  GLuint texture() const;
  int width() const;
  int height() const;
  CameraStatus status() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::video
