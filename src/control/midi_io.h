// MIDI device I/O (RtMidi). One input and one output port at a time.
// RtMidi queues incoming messages on its own thread; poll() drains the queue
// on the main thread, so routing stays single-threaded.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "control/router.h"

namespace palantir::control {

class MidiIO {
 public:
  MidiIO();
  ~MidiIO();

  std::vector<std::string> inputPorts();
  std::vector<std::string> outputPorts();
  // index -1 closes the port.
  bool openInput(int index, std::string& error);
  bool openOutput(int index, std::string& error);
  int inputIndex() const { return inIndex_; }
  int outputIndex() const { return outIndex_; }

  // Drains received note on/off and CC messages as Events.
  // Clock/realtime bytes (0xF8 clock, 0xFA start, 0xFB continue, 0xFC stop) go to `realtime`
  // with timestamps (seconds, from the MIDI driver's own timing).
  void poll(std::vector<Event>& out, std::vector<std::pair<uint8_t, double>>* realtime = nullptr);
  void send(const MidiMessage& m);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  int inIndex_ = -1, outIndex_ = -1;
  double midiTime_ = 0;
};

}  // namespace palantir::control
