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

// A capture format the device offers natively.
struct CameraMode {
  int width = 0, height = 0;
  double fps = 0;
  bool automatic() const { return width <= 0; }
  bool operator==(const CameraMode&) const = default;
};
std::string describe(const CameraMode& m);  // "1280x720 @ 30" or "Automatic"

// The mode to open a device in (Automatic: the largest frame up to 1920x1080, then
// the highest rate). Changing it restarts that device's capture. Kept for the session;
// the app saves and restores the whole table.
void setCameraMode(const std::string& device, const CameraMode& mode);
CameraMode cameraMode(const std::string& device);
std::vector<std::pair<std::string, CameraMode>> cameraModes();  // every device with a chosen mode

struct CameraStatus {
  bool open = false;
  std::string error;   // why the device can't be used ("" if fine)
  int width = 0, height = 0;
  double fps = 0;      // measured capture rate
  uint64_t frames = 0; // frames captured so far
  std::vector<CameraMode> modes;  // what the device offers (known once it has been opened)
};
// Status of a device's capture if a clip has it open (else default: not open).
CameraStatus cameraStatus(const std::string& device);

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
