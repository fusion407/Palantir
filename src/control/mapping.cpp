#include "control/mapping.h"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>

namespace palantir::control {
namespace {

using nlohmann::json;

const char* inputName(InputKind k) {
  switch (k) {
    case InputKind::MidiNote: return "midi-note";
    case InputKind::MidiCC: return "midi-cc";
    case InputKind::Key: return "key";
    case InputKind::Osc: return "osc";
  }
  return "?";
}

const char* actionName(ActionKind k) {
  switch (k) {
    case ActionKind::Param: return "param";
    case ActionKind::TriggerClip: return "trigger-clip";
    case ActionKind::TriggerColumn: return "trigger-column";
    case ActionKind::ClearLayer: return "clear-layer";
    case ActionKind::ClearAll: return "clear-all";
    case ActionKind::TapTempo: return "tap-tempo";
    case ActionKind::Resync: return "resync";
    case ActionKind::NextColumn: return "next-column";
    case ActionKind::PrevColumn: return "prev-column";
    case ActionKind::SelectDeck: return "select-deck";
  }
  return "?";
}

template <class E, size_t N>
bool parseEnum(const std::string& s, E& out, const char* (*name)(E), const E (&all)[N]) {
  for (E e : all) if (s == name(e)) { out = e; return true; }
  return false;
}

constexpr InputKind kInputs[] = {InputKind::MidiNote, InputKind::MidiCC, InputKind::Key, InputKind::Osc};
constexpr ActionKind kActions[] = {ActionKind::Param,     ActionKind::TriggerClip, ActionKind::TriggerColumn,
                                   ActionKind::ClearLayer, ActionKind::ClearAll,   ActionKind::TapTempo,
                                   ActionKind::Resync,    ActionKind::NextColumn,  ActionKind::PrevColumn,
                                   ActionKind::SelectDeck};

}  // namespace

const char* ccModeName(CcMode m) {
  switch (m) {
    case CcMode::RelativeTwos: return "relative-2s";
    case CcMode::RelativeOffset: return "relative-offset";
    case CcMode::RelativeSigned: return "relative-signed";
    default: return "absolute";
  }
}

const char* ccModeLabel(CcMode m) {
  switch (m) {
    case CcMode::RelativeTwos: return "Relative (2's complement)";
    case CcMode::RelativeOffset: return "Relative (64 = centre)";
    case CcMode::RelativeSigned: return "Relative (sign bit)";
    default: return "Absolute";
  }
}

int relativeTicks(CcMode m, int v) {
  v &= 0x7F;
  switch (m) {
    case CcMode::RelativeTwos: return v < 64 ? v : v - 128;
    case CcMode::RelativeOffset: return v - 64;
    case CcMode::RelativeSigned: return v < 64 ? v : -(v - 64);
    default: return 0;
  }
}

void MappingSet::bind(const Binding& in, const Action& action) {
  for (auto& m : mappings)
    if (m.in == in) { m.action = action; return; }
  mappings.push_back({in, action});
}

void MappingSet::remove(size_t index) {
  if (index < mappings.size()) mappings.erase(mappings.begin() + static_cast<std::ptrdiff_t>(index));
}

std::string describe(const Binding& b) {
  const std::string ch = b.channel >= 0 ? " ch" + std::to_string(b.channel + 1) : "";
  switch (b.kind) {
    case InputKind::MidiNote: return "Note " + std::to_string(b.number) + ch;
    case InputKind::MidiCC: return "CC " + std::to_string(b.number) + ch;
    case InputKind::Key: return "Key " + std::to_string(b.number);
    case InputKind::Osc: return "OSC " + b.address;
  }
  return "?";
}

std::string describe(const Action& a) {
  const std::string L = std::to_string(a.layer + 1), C = std::to_string(a.column + 1);
  switch (a.kind) {
    case ActionKind::Param: return a.param;
    case ActionKind::TriggerClip: return "Trigger layer " + L + " column " + C;
    case ActionKind::TriggerColumn: return "Trigger column " + C;
    case ActionKind::ClearLayer: return "Clear layer " + L;
    case ActionKind::ClearAll: return "Clear all";
    case ActionKind::TapTempo: return "Tap tempo";
    case ActionKind::Resync: return "Resync";
    case ActionKind::NextColumn: return "Next column";
    case ActionKind::PrevColumn: return "Previous column";
    case ActionKind::SelectDeck: return "Select deck " + C;
  }
  return "?";
}

bool saveMappings(const MappingSet& set, const std::filesystem::path& file, std::string& error) {
  json j;
  j["name"] = set.name;
  j["feedback"] = {{"playing", set.feedback.playing}, {"pending", set.feedback.pending},
                   {"loaded", set.feedback.loaded}, {"empty", set.feedback.empty}};
  j["mappings"] = json::array();
  for (auto& m : set.mappings) {
    json in = {{"kind", inputName(m.in.kind)}, {"channel", m.in.channel}, {"number", m.in.number}};
    if (m.ccMode != CcMode::Absolute) { in["ccMode"] = ccModeName(m.ccMode); in["step"] = m.step; }
    if (!m.in.address.empty()) in["address"] = m.in.address;
    json act = {{"kind", actionName(m.action.kind)}, {"layer", m.action.layer}, {"column", m.action.column}};
    if (!m.action.param.empty()) act["param"] = m.action.param;
    j["mappings"].push_back({{"input", in}, {"action", act}});
  }
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream f(file);
  if (!f) { error = "cannot write " + file.string(); return false; }
  f << j.dump(2);
  return true;
}

bool loadMappings(MappingSet& set, const std::filesystem::path& file, std::string& error) {
  std::ifstream f(file);
  if (!f) { error = "cannot read " + file.string(); return false; }
  try {
    const json j = json::parse(f);
    MappingSet s;
    s.name = j.value("name", file.stem().string());
    if (j.contains("feedback")) {
      const auto& fb = j["feedback"];
      s.feedback.playing = fb.value("playing", s.feedback.playing);
      s.feedback.pending = fb.value("pending", s.feedback.pending);
      s.feedback.loaded = fb.value("loaded", s.feedback.loaded);
      s.feedback.empty = fb.value("empty", s.feedback.empty);
    }
    for (auto& m : j.at("mappings")) {
      Mapping map;
      const auto& in = m.at("input");
      const auto& act = m.at("action");
      if (!parseEnum(in.at("kind").get<std::string>(), map.in.kind, inputName, kInputs)) continue;
      if (!parseEnum(act.at("kind").get<std::string>(), map.action.kind, actionName, kActions)) continue;
      map.in.channel = in.value("channel", -1);
      map.in.number = in.value("number", 0);
      map.in.address = in.value("address", "");
      const std::string mode = in.value("ccMode", "absolute");
      for (int k = 0; k < static_cast<int>(CcMode::Count); ++k)
        if (mode == ccModeName(static_cast<CcMode>(k))) map.ccMode = static_cast<CcMode>(k);
      map.step = std::clamp(in.value("step", map.step), 1e-4f, 1.f);
      map.action.layer = act.value("layer", -1);
      map.action.column = act.value("column", -1);
      map.action.param = act.value("param", "");
      s.mappings.push_back(map);
    }
    set = std::move(s);
    return true;
  } catch (const std::exception& e) {
    error = std::string("mapping file: ") + e.what();
    return false;
  }
}

MappingSet makeGridTemplate() {
  MappingSet s;
  s.name = "Grid 8x8 (APC mini-style)";
  auto note = [](int n) { return Binding{InputKind::MidiNote, -1, n, {}}; };
  auto cc = [](int n) { return Binding{InputKind::MidiCC, -1, n, {}}; };
  for (int row = 0; row < 8; ++row)
    for (int col = 0; col < 8; ++col)
      s.bind(note(row * 8 + col), {ActionKind::TriggerClip, row, col, {}});
  for (int col = 0; col < 8; ++col) s.bind(note(64 + col), {ActionKind::TriggerColumn, -1, col, {}});
  for (int i = 0; i < 8; ++i) s.bind(note(82 + i), {ActionKind::ClearLayer, 7 - i, -1, {}});
  for (int i = 0; i < 8; ++i)
    s.bind(cc(48 + i), {ActionKind::Param, -1, -1, "layers/" + std::to_string(i + 1) + "/opacity"});
  s.bind(cc(56), {ActionKind::Param, -1, -1, "composition/master"});
  s.bind(note(98), {ActionKind::TapTempo, -1, -1, {}});
  return s;
}

}  // namespace palantir::control
