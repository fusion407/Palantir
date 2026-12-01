#include "core/serialize.h"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>

#include "core/ffgl_meta.h"

namespace palantir::core {
namespace {

using nlohmann::json;
namespace fs = std::filesystem;

// ---- params -------------------------------------------------------------------------

json phaseToJson(const PhaseSource& p) {
  return {{"kind", static_cast<int>(p.kind)}, {"shape", static_cast<int>(p.shape)}, {"seconds", p.seconds},
          {"beats", p.beats},                 {"band", static_cast<int>(p.band)},   {"gain", p.gain},
          {"threshold", p.threshold},         {"from", p.from},                     {"to", p.to}};
}

void phaseFromJson(const json& j, PhaseSource& p) {
  p.kind = static_cast<PhaseKind>(std::clamp(j.value("kind", 0), 0, 3));
  p.shape = static_cast<Shape>(std::clamp(j.value("shape", 3), 0, static_cast<int>(Shape::Count) - 1));
  p.seconds = j.value("seconds", p.seconds);
  p.beats = j.value("beats", p.beats);
  p.band = static_cast<AudioBand>(std::clamp(j.value("band", 0), 0, kAudioBands - 1));
  p.gain = j.value("gain", p.gain);
  p.threshold = j.value("threshold", p.threshold);
  p.from = j.value("from", p.from);
  p.to = j.value("to", p.to);
}

json paramToJson(const Param& p) {
  return {{"name", p.name}, {"value", {p.value[0], p.value[1], p.value[2], p.value[3]}}, {"phase", phaseToJson(p.phase)}};
}

// Applies saved value + phase onto an existing param (matched by the caller).
void applyParam(const json& j, Param& p) {
  if (j.contains("value") && j["value"].is_array())
    for (size_t i = 0; i < 4 && i < j["value"].size(); ++i) p.value[i] = j["value"][i].get<float>();
  if (p.modulatable() || p.type == ParamType::Color || p.type == ParamType::Point2D) {
    const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
    if (p.modulatable()) p.value[0] = std::clamp(p.value[0], lo, hi);
  }
  if (j.contains("phase")) phaseFromJson(j["phase"], p.phase);
}

void applyParamsByName(const json& arr, std::vector<Param>& params, std::vector<std::string>& warnings,
                       const std::string& owner) {
  if (!arr.is_array()) return;
  for (auto& jp : arr) {
    const std::string name = jp.value("name", "");
    bool found = false;
    for (auto& p : params)
      if (p.name == name) { applyParam(jp, p); found = true; break; }
    if (!found) warnings.push_back(owner + ": parameter '" + name + "' no longer exists");
  }
}

// ---- paths ----------------------------------------------------------------------------

// UTF-8 std::string (C++20 u8string would serialize as an array of numbers).
std::string utf8(const std::u8string& s) { return std::string(reinterpret_cast<const char*>(s.data()), s.size()); }

json pathToJson(const fs::path& p, const fs::path& baseDir) {
  json j = {{"path", utf8(p.generic_u8string())}};
  std::error_code ec;
  const fs::path rel = fs::relative(p, baseDir, ec);
  if (!ec && !rel.empty()) j["relative"] = utf8(rel.generic_u8string());
  return j;
}

fs::path pathFromJson(const json& j, const fs::path& baseDir) {
  auto u8 = [](const std::string& s) { return fs::path(reinterpret_cast<const char8_t*>(s.c_str())); };
  if (j.contains("relative")) {
    const fs::path rel = baseDir / u8(j["relative"].get<std::string>());
    std::error_code ec;
    if (fs::exists(rel, ec)) return rel.lexically_normal();
  }
  return u8(j.value("path", ""));
}

// ---- effects ----------------------------------------------------------------------------

json effectsToJson(const std::vector<Effect>& fx, const fs::path& base) {
  json arr = json::array();
  for (auto& e : fx) {
    json params = json::array();
    for (auto& p : e.params) params.push_back(paramToJson(p));
    json je = {{"name", e.name}, {"bypassed", e.bypassed}, {"mix", paramToJson(e.mix)}, {"params", params}};
    je["source"] = pathToJson(e.path, base);
    arr.push_back(je);
  }
  return arr;
}

void effectsFromJson(const json& arr, std::vector<Effect>& out, Composition& c, const fs::path& base,
                     std::vector<std::string>& warnings) {
  if (!arr.is_array()) return;
  for (auto& je : arr) {
    Effect e;
    e.id = c.newId();
    e.name = je.value("name", "effect");
    e.path = je.contains("source") ? pathFromJson(je["source"], base) : fs::path();
    e.bypassed = je.value("bypassed", false);
    e.mix = makeFloatParam(c.newId(), "mix", "Mix", 1.f, 0.f, 1.f);
    if (je.contains("mix")) applyParam(je["mix"], e.mix);
    std::string err;
    if (e.path.extension() == ".dll") {
      FfglInfo info;
      if (queryFfgl(e.path, info, err)) e.params = paramsFromFfgl(info, c);
      else warnings.push_back("FFGL effect '" + e.name + "': " + err);
    } else {
      IsfMeta meta;
      if (parseIsf(e.path, meta, err)) e.params = paramsFromIsf(meta, c);
      else warnings.push_back("effect '" + e.name + "': " + err);
    }
    applyParamsByName(je.value("params", json::array()), e.params, warnings, "effect '" + e.name + "'");
    out.push_back(std::move(e));
  }
}

const char* kindName(SourceKind k) {
  switch (k) {
    case SourceKind::Generator: return "generator";
    case SourceKind::Movie: return "movie";
    case SourceKind::Spout: return "spout";
  }
  return "generator";
}

SourceKind kindFrom(const std::string& s) {
  if (s == "movie") return SourceKind::Movie;
  if (s == "spout") return SourceKind::Spout;
  return SourceKind::Generator;
}

}  // namespace

bool saveComposition(const CompositionFile& f, const fs::path& path, std::string& error) {
  const Composition& c = f.comp;
  const fs::path base = fs::absolute(path).parent_path();
  json j;
  j["format"] = "palantir-composition";
  j["version"] = kCompositionVersion;
  j["name"] = c.name;
  j["width"] = c.width;
  j["height"] = c.height;
  j["bpm"] = f.bpm;
  j["quantize"] = static_cast<int>(c.quantize);
  j["master"] = paramToJson(c.master);
  j["effects"] = effectsToJson(c.effects, base);
  j["columns"] = json::array();
  for (auto& col : c.columns) j["columns"].push_back({{"name", col.name}});
  j["layers"] = json::array();
  for (auto& l : c.layers) {
    json jl = {{"name", l.name},
               {"opacity", paramToJson(l.opacity)},
               {"blend", static_cast<int>(l.blend)},
               {"bypassed", l.bypassed},
               {"transition", l.transitionSeconds},
               {"autopilot", {{"mode", static_cast<int>(l.autopilot.mode)}, {"inBeats", l.autopilot.inBeats},
                              {"amount", l.autopilot.amount}}},
               {"effects", effectsToJson(l.effects, base)}};
    jl["clips"] = json::array();
    for (auto& slot : l.clips) {
      if (!slot) { jl["clips"].push_back(nullptr); continue; }
      const Clip& cl = *slot;
      json params = json::array();
      for (auto& p : cl.params) params.push_back(paramToJson(p));
      json jc = {{"name", cl.name},
                 {"kind", kindName(cl.source.kind)},
                 {"speed", paramToJson(cl.speed)},
                 {"reverse", cl.reverse},
                 {"playMode", static_cast<int>(cl.playMode)},
                 {"cues", {cl.cues[0], cl.cues[1], cl.cues[2], cl.cues[3]}},
                 {"params", params},
                 {"effects", effectsToJson(cl.effects, base)}};
      if (cl.source.kind == SourceKind::Spout) jc["sender"] = utf8(cl.source.path.u8string());
      else jc["source"] = pathToJson(cl.source.path, base);
      jl["clips"].push_back(jc);
    }
    j["layers"].push_back(jl);
  }
  std::error_code ec;
  if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary);
  if (!out) { error = "cannot write " + path.string(); return false; }
  out << j.dump(2);
  return static_cast<bool>(out);
}

bool loadComposition(const fs::path& path, CompositionFile& out, std::vector<std::string>& warnings, std::string& error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) { error = "cannot open " + path.string(); return false; }
  const fs::path base = fs::absolute(path).parent_path();
  try {
    const json j = json::parse(in);
    if (j.value("format", "") != "palantir-composition") { error = "not a Palantir composition"; return false; }
    if (j.value("version", 0) > kCompositionVersion)
      warnings.push_back("file was written by a newer Palantir (version " + std::to_string(j.value("version", 0)) + ")");

    Composition c;
    c.name = j.value("name", path.stem().string());
    c.width = std::clamp(j.value("width", 1920), 16, 8192);
    c.height = std::clamp(j.value("height", 1080), 16, 8192);
    c.quantize = static_cast<Quantize>(std::clamp(j.value("quantize", 0), 0, static_cast<int>(Quantize::Count) - 1));
    c.master = makeFloatParam(c.newId(), "master", "Master", 1.f, 0.f, 1.f);
    if (j.contains("master")) applyParam(j["master"], c.master);
    effectsFromJson(j.value("effects", json::array()), c.effects, c, base, warnings);
    for (auto& jc : j.value("columns", json::array()))
      c.columns.push_back({c.newId(), jc.value("name", "Column " + std::to_string(c.columns.size() + 1))});

    for (auto& jl : j.value("layers", json::array())) {
      Layer l = makeLayer(c, jl.value("name", "Layer"), c.columns.size());
      if (jl.contains("opacity")) applyParam(jl["opacity"], l.opacity);
      l.blend = static_cast<BlendMode>(std::clamp(jl.value("blend", 0), 0, static_cast<int>(BlendMode::Count) - 1));
      l.bypassed = jl.value("bypassed", false);
      l.transitionSeconds = jl.value("transition", 0.f);
      if (jl.contains("autopilot")) {
        const auto& ja = jl["autopilot"];
        l.autopilot.mode = static_cast<AutopilotMode>(std::clamp(ja.value("mode", 0), 0, static_cast<int>(AutopilotMode::Count) - 1));
        l.autopilot.inBeats = ja.value("inBeats", true);
        l.autopilot.amount = ja.value("amount", 8.f);
      }
      effectsFromJson(jl.value("effects", json::array()), l.effects, c, base, warnings);
      const auto clips = jl.value("clips", json::array());
      for (size_t m = 0; m < clips.size() && m < l.clips.size(); ++m) {
        const json& jc = clips[m];
        if (jc.is_null()) continue;
        Clip cl;
        cl.id = c.newId();
        cl.name = jc.value("name", "clip");
        cl.source.kind = kindFrom(jc.value("kind", "generator"));
        if (cl.source.kind == SourceKind::Spout) {
          const std::string sender = jc.value("sender", "");
          cl.source.path = fs::path(reinterpret_cast<const char8_t*>(sender.c_str()));
        } else {
          cl.source.path = jc.contains("source") ? pathFromJson(jc["source"], base) : fs::path();
          std::error_code ec;
          if (!fs::exists(cl.source.path, ec)) warnings.push_back("missing media: " + cl.source.path.string());
        }
        cl.speed = makeFloatParam(c.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
        if (jc.contains("speed")) applyParam(jc["speed"], cl.speed);
        cl.reverse = jc.value("reverse", false);
        cl.playMode = static_cast<PlayMode>(std::clamp(jc.value("playMode", 0), 0, static_cast<int>(PlayMode::Count) - 1));
        if (jc.contains("cues") && jc["cues"].is_array())
          for (size_t q = 0; q < static_cast<size_t>(kCueSlots) && q < jc["cues"].size(); ++q) cl.cues[q] = jc["cues"][q].get<double>();
        if (cl.source.kind == SourceKind::Generator) {
          IsfMeta meta;
          std::string err;
          if (parseIsf(cl.source.path, meta, err)) cl.params = paramsFromIsf(meta, c);
        }
        applyParamsByName(jc.value("params", json::array()), cl.params, warnings, "clip '" + cl.name + "'");
        effectsFromJson(jc.value("effects", json::array()), cl.effects, c, base, warnings);
        l.clips[m] = std::move(cl);
      }
      c.layers.push_back(std::move(l));
    }
    out.comp = std::move(c);
    out.bpm = std::clamp(j.value("bpm", 120.0), 20.0, 400.0);
    return true;
  } catch (const std::exception& e) {
    error = std::string("composition file: ") + e.what();
    return false;
  }
}

}  // namespace palantir::core
