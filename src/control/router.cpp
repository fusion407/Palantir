#include "control/router.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "core/paths.h"

namespace palantir::control {

using namespace palantir::core;

namespace {

constexpr const char* kPrefix = "/palantir/";

bool matches(const Binding& b, const Event& e) {
  if (b.kind != e.kind) return false;
  switch (b.kind) {
    case InputKind::MidiNote:
    case InputKind::MidiCC: return b.number == e.number && (b.channel < 0 || b.channel == e.channel);
    case InputKind::Key: return b.number == e.number;
    case InputKind::Osc: return b.address == e.address;
  }
  return false;
}

float normalize(const Param& p, float v) {
  const float range = p.max - p.min;
  return range != 0.f ? std::clamp((v - p.min) / range, 0.f, 1.f) : 0.f;
}

// Splits "a/b/c" into parts.
std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= s.size()) {
    const size_t slash = s.find('/', start);
    parts.push_back(s.substr(start, slash == std::string::npos ? std::string::npos : slash - start));
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  return parts;
}

int toIndex(const std::string& s) {  // "3" -> 2 (0-based); -1 if not a positive number
  char* end = nullptr;
  const long v = std::strtol(s.c_str(), &end, 10);
  return (end && *end == 0 && v > 0) ? static_cast<int>(v - 1) : -1;
}

void setNormalized(const Param& p, float n, std::vector<Command>& out) {
  float v = p.min + std::clamp(n, 0.f, 1.f) * (p.max - p.min);
  if (p.type == ParamType::Bool) v = n >= 0.5f ? 1.f : 0.f;
  out.push_back(cmd::SetParam{p.id, {v, p.value[1], p.value[2], p.value[3]}});
}

}  // namespace

bool Router::handle(const Event& e, const Engine& engine, std::vector<Command>& out) {
  const bool press = e.value > 0.f;

  // Learn: the first press (or any CC / OSC move) binds to the armed target.
  if (learnMode && learnTarget_ && (press || e.kind == InputKind::MidiCC || e.kind == InputKind::Osc)) {
    Binding b{e.kind, -1, e.number, {}};
    if (e.kind == InputKind::MidiNote || e.kind == InputKind::MidiCC) b.channel = e.channel;
    if (e.kind == InputKind::Osc) { b.address = e.address; b.number = 0; }
    // Relearning a control keeps how its CC is read (an encoder stays an encoder).
    const Mapping* before = nullptr;
    for (const auto& m : set_.mappings)
      if (matches(m.in, e)) { before = &m; break; }
    const CcMode mode = before ? before->ccMode : CcMode::Absolute;
    const float step = before ? before->step : Mapping{}.step;
    set_.bind(b, *learnTarget_);
    for (auto& m : set_.mappings)
      if (m.in == b) { m.ccMode = mode; m.step = step; }
    lastLearned_ = describe(b) + "  ->  " + describe(*learnTarget_);
    learnTarget_.reset();
    changed_ = true;
    resetFeedback();
    return true;
  }

  bool handled = false;
  for (const auto& m : set_.mappings)
    if (matches(m.in, e)) handled |= fire(m, e, engine, out);
  if (!handled && e.kind == InputKind::Osc) handled = handleBuiltinOsc(e, engine, out);
  return handled;
}

bool Router::fire(const Mapping& m, const Event& e, const Engine& engine, std::vector<Command>& out) {
  const auto& comp = engine.composition();
  const bool press = e.value > 0.f;
  const bool momentary = e.kind == InputKind::MidiNote || e.kind == InputKind::Key;
  const Action& a = m.action;

  // Endless encoder: the value is a number of ticks, not a position.
  if (e.kind == InputKind::MidiCC && m.ccMode != CcMode::Absolute) {
    const int ticks = relativeTicks(m.ccMode, static_cast<int>(std::lround(e.value * 127.f)));
    if (ticks == 0) return true;
    if (a.kind == ActionKind::NextColumn || a.kind == ActionKind::PrevColumn) {  // turn right = next
      const bool next = (ticks > 0) == (a.kind == ActionKind::NextColumn);
      out.push_back(next ? Command{cmd::NextColumn{}} : Command{cmd::PrevColumn{}});
      return true;
    }
    if (a.kind != ActionKind::Param) return true;  // triggers ignore encoders
    const Param* p = resolveParam(comp, a.param);
    if (!p) return false;
    float from = normalize(*p, p->value[0]);
    if (auto it = relative_.find(p->id); it != relative_.end() && it->second.first == p->value[0]) from = it->second.second;
    const float to = std::clamp(from + static_cast<float>(ticks) * m.step, 0.f, 1.f);
    relative_[p->id] = {p->value[0], to};
    if (p->type == ParamType::Bool) setNormalized(*p, ticks > 0 ? 1.f : 0.f, out);
    else setNormalized(*p, to, out);
    return true;
  }

  if (a.kind == ActionKind::Param) {
    const Param* p = resolveParam(comp, a.param);
    if (!p) return false;
    if (p->type == ParamType::Bool && momentary) {
      if (press) setNormalized(*p, p->value[0] >= 0.5f ? 0.f : 1.f, out);  // toggle on press
    } else if (momentary) {
      setNormalized(*p, press ? 1.f : 0.f, out);  // pad = momentary max/min
    } else {
      setNormalized(*p, e.kind == InputKind::Osc && e.args.empty() ? 1.f : e.value, out);
    }
    return true;
  }
  // Everything else fires on press (CC: when it crosses the middle upwards is approximated by > 0.5).
  if (!press || (e.kind == InputKind::MidiCC && e.value < 0.5f)) return true;
  switch (a.kind) {
    case ActionKind::TriggerClip: out.push_back(cmd::TriggerClip{a.layer, a.column}); break;
    case ActionKind::TriggerColumn: out.push_back(cmd::TriggerColumn{a.column}); break;
    case ActionKind::ClearLayer: out.push_back(cmd::ClearLayer{a.layer}); break;
    case ActionKind::ClearAll: out.push_back(cmd::ClearAll{}); break;
    case ActionKind::TapTempo: out.push_back(cmd::TapTempo{}); break;
    case ActionKind::Resync: out.push_back(cmd::Resync{}); break;
    case ActionKind::NextColumn: out.push_back(cmd::NextColumn{}); break;
    case ActionKind::PrevColumn: out.push_back(cmd::PrevColumn{}); break;
    case ActionKind::SelectDeck: out.push_back(cmd::SelectDeck{a.column}); break;
    default: break;
  }
  return true;
}

bool Router::handleBuiltinOsc(const Event& e, const Engine& engine, std::vector<Command>& out) {
  if (e.address.rfind(kPrefix, 0) != 0) return false;
  const std::string path = e.address.substr(std::char_traits<char>::length(kPrefix));
  const bool press = e.args.empty() || e.args[0].asFloat() > 0.f;
  const auto parts = split(path);

  if (path == "clear") { if (press) out.push_back(cmd::ClearAll{}); return true; }
  if (path == "next") { if (press) out.push_back(cmd::NextColumn{}); return true; }
  if (path == "prev") { if (press) out.push_back(cmd::PrevColumn{}); return true; }
  if (path == "tempo/tap") { if (press) out.push_back(cmd::TapTempo{}); return true; }
  if (path == "tempo/resync") { if (press) out.push_back(cmd::Resync{}); return true; }
  if (path == "tempo/bpm" && !e.args.empty()) { out.push_back(cmd::SetBpm{e.args[0].asFloat()}); return true; }
  if (parts.size() == 3 && parts[0] == "columns" && parts[2] == "connect") {
    const int c = toIndex(parts[1]);
    if (c >= 0 && press) out.push_back(cmd::TriggerColumn{c});
    return c >= 0;
  }
  if (parts.size() == 3 && parts[0] == "decks" && parts[2] == "select") {
    const int d = toIndex(parts[1]);
    if (d >= 0 && press) out.push_back(cmd::SelectDeck{d});
    return d >= 0;
  }
  if (parts.size() == 3 && parts[0] == "layers" && parts[2] == "clear") {
    const int l = toIndex(parts[1]);
    if (l >= 0 && press) out.push_back(cmd::ClearLayer{l});
    return l >= 0;
  }
  if (parts.size() == 5 && parts[0] == "layers" && parts[2] == "clips" && parts[4] == "connect") {
    const int l = toIndex(parts[1]), c = toIndex(parts[3]);
    if (l >= 0 && c >= 0 && press) out.push_back(cmd::TriggerClip{l, c});
    return l >= 0 && c >= 0;
  }
  if (const Param* p = resolveParam(engine.composition(), path); p && !e.args.empty()) {
    setNormalized(*p, e.args[0].asFloat(), out);
    return true;
  }
  return false;
}

void Router::midiFeedback(const Engine& engine, std::vector<MidiMessage>& out) {
  const auto& comp = engine.composition();
  const auto& fb = set_.feedback;
  auto pendingFor = [&](int layer, int column) {
    for (auto& p : engine.pending())
      if (p.column == column && (p.layer == layer || (p.layer < 0 && comp.clipAt(layer, column)))) return true;
    return false;
  };
  const bool blinkOn = std::fmod(engine.beats(), 0.5) < 0.25;
  auto emit = [&](uint8_t status, uint8_t d1, int value) {
    const uint8_t d2 = static_cast<uint8_t>(std::clamp(value, 0, 127));
    const uint32_t key = (uint32_t(status) << 8) | d1;
    auto it = sentMidi_.find(key);
    if (it != sentMidi_.end() && it->second == d2) return;
    sentMidi_[key] = d2;
    out.push_back({status, d1, d2});
  };

  for (const auto& m : set_.mappings) {
    if (m.in.kind != InputKind::MidiNote && m.in.kind != InputKind::MidiCC) continue;
    const uint8_t ch = static_cast<uint8_t>(std::max(0, m.in.channel) & 0x0F);
    const uint8_t num = static_cast<uint8_t>(m.in.number & 0x7F);
    const Action& a = m.action;
    if (m.in.kind == InputKind::MidiCC) {
      if (a.kind != ActionKind::Param) continue;
      if (const Param* p = resolveParam(comp, a.param))
        emit(static_cast<uint8_t>(0xB0 | ch), num, static_cast<int>(std::lround(normalize(*p, p->value[0]) * 127)));
      continue;
    }
    int vel = fb.empty;
    switch (a.kind) {
      case ActionKind::TriggerClip:
        if (!comp.clipAt(a.layer, a.column)) vel = fb.empty;
        else if (comp.layers[static_cast<size_t>(a.layer)].activeColumn == a.column) vel = fb.playing;
        else if (pendingFor(a.layer, a.column)) vel = blinkOn ? fb.pending : fb.loaded;
        else vel = fb.loaded;
        break;
      case ActionKind::TriggerColumn:
        vel = a.column >= 0 && a.column == engine.lastColumn() ? fb.playing
              : a.column >= 0 && a.column < static_cast<int>(comp.columns.size()) ? fb.loaded : fb.empty;
        break;
      case ActionKind::ClearLayer:
        vel = a.layer >= 0 && a.layer < static_cast<int>(comp.layers.size()) &&
                      comp.layers[static_cast<size_t>(a.layer)].activeColumn != -1
                  ? fb.playing : fb.empty;
        break;
      case ActionKind::SelectDeck:
        vel = a.column == comp.activeDeck ? fb.playing : a.column < static_cast<int>(comp.decks.size()) ? fb.loaded : fb.empty;
        break;
      case ActionKind::TapTempo:
        vel = std::fmod(engine.beats(), 1.0) < 0.15 ? fb.playing : fb.empty;  // flashes on the beat
        break;
      case ActionKind::Param:
        if (const Param* p = resolveParam(comp, a.param))
          vel = p->type == ParamType::Bool ? (p->value[0] >= 0.5f ? fb.playing : fb.empty)
                                           : static_cast<int>(std::lround(normalize(*p, p->value[0]) * 127));
        break;
      default: continue;
    }
    emit(static_cast<uint8_t>(0x90 | ch), num, vel);
  }
}

void Router::oscFeedback(const Engine& engine, std::vector<OscMessage>& out) {
  const auto& comp = engine.composition();
  auto emit = [&](const std::string& address, float v, bool asInt) {
    auto it = sentOsc_.find(address);
    if (it != sentOsc_.end() && std::abs(it->second - v) < 1e-4f) return;
    sentOsc_[address] = v;
    OscMessage m{address, {}};
    if (asInt) m.add(static_cast<int32_t>(v)); else m.add(v);
    out.push_back(std::move(m));
  };
  for (auto& r : listParams(comp)) emit(kPrefix + r.path, normalize(*r.param, r.param->value[0]), false);
  for (size_t n = 0; n < comp.layers.size(); ++n)
    for (size_t m = 0; m < comp.layers[n].clips.size(); ++m)
      if (comp.layers[n].clips[m])
        emit(std::string(kPrefix) + "layers/" + std::to_string(n + 1) + "/clips/" + std::to_string(m + 1) + "/connected",
             comp.layers[n].activeColumn == static_cast<int>(m) ? 1.f : 0.f, true);
  emit(std::string(kPrefix) + "tempo/bpm", static_cast<float>(engine.clock().bpm()), false);
  emit(std::string(kPrefix) + "tempo/beat", static_cast<float>(static_cast<int>(std::floor(engine.beats())) & 3), true);
}

}  // namespace palantir::control
