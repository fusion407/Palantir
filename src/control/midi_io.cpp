#include "control/midi_io.h"

#include <RtMidi.h>

namespace palantir::control {

struct MidiIO::Impl {
  std::unique_ptr<RtMidiIn> in;
  std::unique_ptr<RtMidiOut> out;
  std::string lastError;
};

MidiIO::MidiIO() : impl_(std::make_unique<Impl>()) {
  try {
    impl_->in = std::make_unique<RtMidiIn>();
    impl_->in->ignoreTypes(true, false, true);  // drop sysex and active sensing; keep timing (MIDI clock)
    impl_->out = std::make_unique<RtMidiOut>();
  } catch (const RtMidiError& e) {
    impl_->lastError = e.getMessage();
  }
}

MidiIO::~MidiIO() = default;

std::vector<std::string> MidiIO::inputPorts() {
  std::vector<std::string> names;
  if (!impl_->in) return names;
  const unsigned n = impl_->in->getPortCount();
  for (unsigned i = 0; i < n; ++i) names.push_back(impl_->in->getPortName(i));
  return names;
}

std::vector<std::string> MidiIO::outputPorts() {
  std::vector<std::string> names;
  if (!impl_->out) return names;
  const unsigned n = impl_->out->getPortCount();
  for (unsigned i = 0; i < n; ++i) names.push_back(impl_->out->getPortName(i));
  return names;
}

bool MidiIO::openInput(int index, std::string& error) {
  if (!impl_->in) { error = impl_->lastError.empty() ? "MIDI unavailable" : impl_->lastError; return false; }
  try {
    if (impl_->in->isPortOpen()) impl_->in->closePort();
    inIndex_ = -1;
    if (index < 0) return true;
    impl_->in->openPort(static_cast<unsigned>(index));
    inIndex_ = index;
    return true;
  } catch (const RtMidiError& e) {
    error = e.getMessage();
    return false;
  }
}

bool MidiIO::openOutput(int index, std::string& error) {
  if (!impl_->out) { error = impl_->lastError.empty() ? "MIDI unavailable" : impl_->lastError; return false; }
  try {
    if (impl_->out->isPortOpen()) impl_->out->closePort();
    outIndex_ = -1;
    if (index < 0) return true;
    impl_->out->openPort(static_cast<unsigned>(index));
    outIndex_ = index;
    return true;
  } catch (const RtMidiError& e) {
    error = e.getMessage();
    return false;
  }
}

void MidiIO::poll(std::vector<Event>& out, std::vector<std::pair<uint8_t, double>>* realtime) {
  if (!impl_->in || !impl_->in->isPortOpen()) return;
  std::vector<unsigned char> msg;
  for (int guard = 0; guard < 1024; ++guard) {
    double delta = 0;
    try {
      delta = impl_->in->getMessage(&msg);
    } catch (const RtMidiError&) {
      return;
    }
    if (msg.empty()) return;
    midiTime_ += delta;
    if (msg.size() == 1 && msg[0] >= 0xF8) {
      if (realtime) realtime->emplace_back(msg[0], midiTime_);
      continue;
    }
    if (msg.size() < 3) continue;
    const int type = msg[0] & 0xF0, ch = msg[0] & 0x0F;
    Event e;
    e.channel = ch;
    e.number = msg[1];
    if (type == 0x90 || type == 0x80) {
      e.kind = InputKind::MidiNote;
      e.value = type == 0x90 ? msg[2] / 127.f : 0.f;  // note-on with velocity 0 is a note-off
    } else if (type == 0xB0) {
      e.kind = InputKind::MidiCC;
      e.value = msg[2] / 127.f;
    } else {
      continue;
    }
    out.push_back(e);
  }
}

void MidiIO::send(const MidiMessage& m) {
  if (!impl_->out || !impl_->out->isPortOpen()) return;
  const std::vector<unsigned char> bytes{m.status, m.data1, m.data2};
  try {
    impl_->out->sendMessage(&bytes);
  } catch (const RtMidiError&) {
  }
}

}  // namespace palantir::control
