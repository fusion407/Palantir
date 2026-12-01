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
  void poll(std::vector<Event>& out);
  void send(const MidiMessage& m);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  int inIndex_ = -1, outIndex_ = -1;
};

}  // namespace palantir::control
